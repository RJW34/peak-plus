/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * settings.c: see settings.h.
 */
#include <stdio.h>
#include <string.h>
#include "settings.h"
#include "card.h"
#include "json.h"
#include "sd.h"

#define CONFIG "Project+/ppw_net.json"
#define BACKUP "Project+/pf/ppwnet/backup/ppw_net.json"

typedef struct {
	const char *label, *key;
	int kind, def, value, file_has;
	const char *help;
	int on; /* PEAK_ONOFF: 0: true and false in the file, else this number and 0 */
} Setting;

static Setting settings[] = {
	{"Peak+ Auto Updates", "update", PEAK_ONOFF, 1, 0, 0,
	 "Peak+ checks for a new release each time Project+ starts."},
	{"Peak+ Update Channel", "channel", PEAK_CHANNEL, 0, 0, 0,
	 "Stable: tested releases. Beta: releases still being tested."},
	{"Peak+ Ranked", "ranked", PEAK_ONOFF, 1, 0, 0, "Show Ranked in the online menu."},
	{"Peak+ Chat", "chat", PEAK_ONOFF, 1, 0, 0,
	 "Brawl Online's chat on the character select (also off when Disable Chat is on)."},
	{"Peak+ Low Latency", "lowLatency", PEAK_FRAMES, 3, 0, 0,
	 "Frames of delay saved online: 3 is the tested default, 0 is off."},
	{"Peak+ Low Latency Offline", "lowLatencyOffline", PEAK_ONOFF, 0, 0, 0,
	 "The same saving in offline matches."},
	{"Peak+ Rollback", "rollback", PEAK_ONOFF, 0, 0, 0,
	 "Beta: 1v1 matches with rollback instead of input delay.", 4},
};
#define NSET (int)(sizeof(settings) / sizeof(settings[0]))

static char cfg[8192];
static int cfg_len = -1;

int peak_settings_count(void) { return NSET; }
const char *peak_setting_label(int i) { return settings[i].label; }
const char *peak_setting_help(int i) { return settings[i].help; }
int peak_setting_kind(int i) { return settings[i].kind; }
int peak_setting_value(int i) { return settings[i].value; }
void peak_setting_set(int i, int value) { settings[i].value = value; }

int peak_settings_load(void)
{
	int i;
	cfg_len = sd_read(CONFIG, cfg, sizeof(cfg) - 512);
	for (i = 0; i < NSET; ++i) {
		Setting *s = &settings[i];
		JsonSpan v;
		s->value = s->def;
		s->file_has = 0;
		if (cfg_len <= 0 || json_get((JsonSpan){cfg, (uint32_t)cfg_len}, s->key, &v) != 0)
			continue;
		s->file_has = 1;
		if (s->on) {
			uint32_t n;
			if (json_u32(v, &n) == 0)
				s->value = n != 0;
		} else if (s->kind == PEAK_ONOFF) {
			int b;
			if (json_bool(v, &b) == 0)
				s->value = b;
		} else if (s->kind == PEAK_FRAMES) {
			uint32_t n;
			if (json_u32(v, &n) == 0 && n <= 7)
				s->value = (int)n;
		} else {
			char ch[16];
			s->value = json_string(v, ch, sizeof(ch)) == 0 && strcmp(ch, "beta") == 0;
		}
	}
	return cfg_len > 0 ? 0 : -1;
}

int peak_settings_save(void)
{
	int i;
	uint32_t len;
	static char again[8192];
	int n;
	if (cfg_len <= 0)
		return -1;
	n = sd_read(CONFIG, again, sizeof(again));
	if (n != cfg_len || memcmp(again, cfg, n) != 0)
		return -1; /* changed under us */
	len = (uint32_t)cfg_len;
	for (i = 0; i < NSET && len; ++i) {
		const Setting *s = &settings[i];
		char value[16];
		if (s->value == s->def && !s->file_has)
			continue;
		if (s->on)
			snprintf(value, sizeof(value), "%d", s->value ? s->on : 0);
		else if (s->kind == PEAK_ONOFF)
			snprintf(value, sizeof(value), "%s", s->value ? "true" : "false");
		else if (s->kind == PEAK_FRAMES)
			snprintf(value, sizeof(value), "%d", s->value);
		else
			snprintf(value, sizeof(value), "\"%s\"", s->value ? "beta" : "stable");
		len = card_config_set(cfg, len, sizeof(cfg), s->key, value);
	}
	if (!len)
		return -1;
	if (len == (uint32_t)cfg_len && memcmp(again, cfg, len) == 0)
		return 0;
	if (!sd_exists(BACKUP))
		sd_write(BACKUP, again, (uint32_t)n);
	if (sd_write(CONFIG, cfg, len) != 0)
		return -1;
	cfg_len = (int)len;
	for (i = 0; i < NSET; ++i)
		settings[i].file_has = settings[i].file_has || settings[i].value != settings[i].def;
	return 0;
}
