/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * sd.c: see sd.h.
 */
#include <fat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "sd.h"
#include "json.h"
#include "crypto/sha256.h"

#define UPDATE_DEFAULT_URL "http://peakplus.walterfam.xyz" /* online/wii/update.cpp's */
#define CHUNK 16384
static unsigned char chunk[CHUNK] __attribute__((aligned(32)));

int sd_init(void)
{
	return fatInitDefault() ? 0 : -1;
}

void sd_full(const char *path, char *out, uint32_t cap)
{
	snprintf(out, cap, "sd:/%s", path);
}

int sd_read(const char *path, char *buf, uint32_t cap)
{
	char full[160];
	FILE *f;
	size_t n;
	sd_full(path, full, sizeof(full));
	f = fopen(full, "rb");
	if (!f)
		return -1;
	n = fread(buf, 1, cap, f);
	fclose(f);
	if (n >= cap)
		return -1;
	buf[n] = 0;
	return (int)n;
}

int sd_exists(const char *path)
{
	char full[160];
	struct stat st;
	sd_full(path, full, sizeof(full));
	return stat(full, &st) == 0;
}

int sd_hash(const char *path, uint32_t *size, uint8_t sha256[32])
{
	char full[160];
	PpwSha256 sha;
	FILE *f;
	size_t n;
	sd_full(path, full, sizeof(full));
	f = fopen(full, "rb");
	if (!f)
		return -1;
	ppw_sha256_init(&sha);
	*size = 0;
	while ((n = fread(chunk, 1, CHUNK, f)) > 0) {
		ppw_sha256_update(&sha, chunk, (uint32_t)n);
		*size += (uint32_t)n;
	}
	fclose(f);
	ppw_sha256_final(&sha, sha256);
	return 0;
}

void sd_mkdirs(const char *path)
{
	char full[160];
	char *p;
	sd_full(path, full, sizeof(full));
	for (p = full + 4; *p; ++p)
		if (*p == '/') {
			*p = 0;
			mkdir(full, 0777);
			*p = '/';
		}
}

int sd_commit_tmp(const char *path)
{
	char full[160], tmp[168];
	sd_full(path, full, sizeof(full));
	snprintf(tmp, sizeof(tmp), "%s.tmp", full);
	remove(full);
	return rename(tmp, full) == 0 ? 0 : -1;
}

int sd_write(const char *path, const void *data, uint32_t len)
{
	char full[160], tmp[168];
	FILE *f;
	int ok;
	sd_mkdirs(path);
	sd_full(path, full, sizeof(full));
	snprintf(tmp, sizeof(tmp), "%s.tmp", full);
	f = fopen(tmp, "wb");
	if (!f)
		return -1;
	ok = fwrite(data, 1, len, f) == len;
	ok = fclose(f) == 0 && ok;
	if (ok) {
		/* read back */
		char *back = malloc(len + 1);
		f = back ? fopen(tmp, "rb") : NULL;
		ok = f && fread(back, 1, len + 1, f) == len && memcmp(back, data, len) == 0;
		if (f)
			fclose(f);
		free(back);
	}
	if (!ok) {
		remove(tmp);
		return -1;
	}
	return sd_commit_tmp(path);
}

int sd_contains(const char *path, const char *marker)
{
	char full[160];
	const size_t m = strlen(marker);
	FILE *f;
	size_t n, i;
	int found = 0;
	sd_full(path, full, sizeof(full));
	f = fopen(full, "rb");
	if (!f)
		return 0;
	while (!found && (n = fread(chunk, 1, CHUNK, f)) > 0) {
		for (i = 0; i + m <= n; ++i)
			if (memcmp(chunk + i, marker, m) == 0) {
				found = 1;
				break;
			}
		if (n < CHUNK)
			break;
		fseek(f, -(long)m, SEEK_CUR);
	}
	fclose(f);
	return found;
}

int sd_copy(const char *from, const char *to)
{
	char a[160], b[168];
	FILE *in, *out;
	size_t n;
	int ok = 1;
	sd_full(from, a, sizeof(a));
	sd_mkdirs(to);
	sd_full(to, b, sizeof(b));
	in = fopen(a, "rb");
	if (!in)
		return -1;
	out = fopen(b, "wb");
	if (!out) {
		fclose(in);
		return -1;
	}
	while (ok && (n = fread(chunk, 1, CHUNK, in)) > 0)
		ok = fwrite(chunk, 1, n, out) == n;
	fclose(in);
	ok = fclose(out) == 0 && ok;
	return ok ? 0 : -1;
}

static void str(JsonSpan obj, const char *key, char *out, uint32_t cap)
{
	JsonSpan v;
	out[0] = 0;
	if (json_get(obj, key, &v) != 0 || json_string(v, out, cap) != 0)
		out[0] = 0;
}

/* <version>3.2.1</version> */
static void xml_value(const char *text, const char *tag, char *out, uint32_t cap)
{
	char open[32], close[32];
	const char *a, *b;
	out[0] = 0;
	snprintf(open, sizeof(open), "<%s>", tag);
	snprintf(close, sizeof(close), "</%s>", tag);
	a = strstr(text, open);
	if (!a)
		return;
	a += strlen(open);
	b = strstr(a, close);
	if (!b || (uint32_t)(b - a) + 1 > cap)
		return;
	memcpy(out, a, b - a);
	out[b - a] = 0;
}

/* "PPWNET 0.5.4:" in the main module's bytes, for hand-installed files (they have no manifest). */
static void factory_version(char *out, uint32_t cap)
{
	char full[160];
	FILE *f;
	size_t n, i;
	out[0] = 0;
	sd_full("Project+/pf/ppwnet/PPWNET_main.rel", full, sizeof(full));
	f = fopen(full, "rb");
	if (!f)
		return;
	while ((n = fread(chunk, 1, CHUNK, f)) > 0 && !out[0]) {
		for (i = 0; i + 16 < n; ++i)
			if (memcmp(chunk + i, "PPWNET 0.", 9) == 0) {
				size_t j = 7, k = 0;
				out[k++] = 'v';
				while (k + 1 < cap && j < 16 && ((chunk[i + j] >= '0' && chunk[i + j] <= '9') || chunk[i + j] == '.'))
					out[k++] = (char)chunk[i + j++];
				out[k] = 0;
				break;
			}
		if (n < CHUNK)
			break;
		fseek(f, -16, SEEK_CUR);
	}
	fclose(f);
}

void sd_status(CardStatus *s)
{
	static char buf[8192];
	char path[96];
	int n, i;
	memset(s, 0, sizeof(*s));
	snprintf(s->channel, sizeof(s->channel), "stable");
	snprintf(s->url, sizeof(s->url), "%s", UPDATE_DEFAULT_URL);
	s->updates_on = 1;
	n = sd_read("Project+/ppw_net.json", buf, sizeof(buf));
	if (n > 0) {
		JsonSpan obj = {buf, (uint32_t)n}, v;
		int on = 1;
		char url[96], channel[16];
		s->have_config = 1;
		str(obj, "connectCode", s->code, sizeof(s->code));
		str(obj, "displayName", s->name, sizeof(s->name));
		str(obj, "appVersion", s->app_version, sizeof(s->app_version));
		if (json_get(obj, "update", &v) == 0 && json_bool(v, &on) == 0)
			s->updates_on = on;
		if (json_get(obj, "updateUrl", &v) == 0) {
			if (json_string(v, url, sizeof(url)) == 0)
				snprintf(s->url, sizeof(s->url), "%s", url);
			else
				s->url[0] = 0;
		}
		str(obj, "channel", channel, sizeof(channel));
		if (channel[0])
			snprintf(s->channel, sizeof(s->channel), "%s", channel);
	}
	for (i = 0; i < 2; ++i) {
		snprintf(path, sizeof(path), "Project+/pf/ppwnet/slot%d/installed.txt", i + 1);
		n = sd_read(path, buf, sizeof(buf));
		s->slot_valid[i] = n > 0 && upd_installed_parse(buf, (uint32_t)n, &s->slot[i]) == 0;
		snprintf(path, sizeof(path), "Project+/pf/ppwnet/slot%d/manifest.json", i + 1);
		n = s->slot_valid[i] ? sd_read(path, buf, sizeof(buf)) : -1;
		if (n > 0) {
			JsonSpan obj = {buf, (uint32_t)n};
			str(obj, "brawlOnline", s->slot_bo[i], sizeof(s->slot_bo[i]));
		}
	}
	n = sd_read("Project+/pf/ppwnet/boot.txt", buf, sizeof(buf));
	if (n > 0)
		upd_boot_parse(buf, (uint32_t)n, &s->boot);
	{
		/* PPS1's choice, as far as the card tells: the best valid slot that is not marked bad */
		int order[2];
		const int k = upd_boot_order(&s->boot, 0, s->slot, s->slot_valid, 1000, order);
		s->running = k > 0 ? order[0] : 0;
	}
	if (s->running) {
		snprintf(s->peak_version, sizeof(s->peak_version), "%s", s->slot[s->running - 1].version);
		snprintf(s->bo_version, sizeof(s->bo_version), "%s", s->slot_bo[s->running - 1]);
	} else
		factory_version(s->peak_version, sizeof(s->peak_version));
	if (!s->bo_version[0])
		snprintf(s->bo_version, sizeof(s->bo_version), "%s", s->app_version);
	n = sd_read("Project+/info.xml", buf, sizeof(buf));
	if (n > 0)
		xml_value(buf, "version", s->pplus_version, sizeof(s->pplus_version));
	s->have_pps1 = sd_exists("Project+/pf/plugins/PPS1.rel");
	/* Play: Project+'s own launcher in its own folder. Its boot.dol loads boot.elf (and later
	 * loader.dol) from the folder its first argument names, so the folder must hold them. A copy of it
	 * that ours replaced (pplus_launcher.dol, kept by the installer) works only where its boot.elf is. */
	if (sd_exists("apps/project+/boot.elf") && sd_exists("apps/project+/boot.dol")) {
		snprintf(s->pplus_launcher, sizeof(s->pplus_launcher), "apps/project+/boot.dol");
		snprintf(s->pplus_argv0, sizeof(s->pplus_argv0), "sd:/apps/project+/boot.dol");
		s->have_pplus_launcher = 1;
	} else if (sd_exists(LAUNCHER_HOME "boot.elf") && sd_exists(LAUNCHER_HOME "pplus_launcher.dol")) {
		snprintf(s->pplus_launcher, sizeof(s->pplus_launcher), LAUNCHER_HOME "pplus_launcher.dol");
		snprintf(s->pplus_argv0, sizeof(s->pplus_argv0), "sd:/" LAUNCHER_HOME "boot.dol");
		s->have_pplus_launcher = 1;
	}
}
