/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * logs.c: see logs.h.
 */
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include "logs.h"
#include "card.h"
#include "sd.h"

static const char *const NAMES[] = {"ppo_loader.txt", "ppo_log.txt", "ppwnet_loader.txt", "ppw_net_log.txt",
				    "ppw_update.txt", "ppwupd_loader.txt", "pps1_log.txt", "pps3_log.txt"};

static int wanted(const char *name)
{
	const size_t n = strlen(name);
	if (n < 5 || strcmp(name + n - 4, ".txt") != 0)
		return 0;
	return strncmp(name, "last_", 5) == 0 || strncmp(name, "ppw_timing_", 11) == 0;
}

int logs_collect(char *out, unsigned cap)
{
	static char buf[8192];
	char dir[48], from[128], to[128], line[160];
	int n, copied = 0;
	unsigned i;
	CardStatus st;
	for (n = 1; n < 1000; ++n) {
		snprintf(dir, sizeof(dir), "peakplus_logs/%d", n);
		if (!sd_exists(dir))
			break;
	}
	snprintf(out, cap, "%s", dir);
	for (i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); ++i) {
		snprintf(from, sizeof(from), "Project+/%s", NAMES[i]);
		snprintf(to, sizeof(to), "%s/%s", dir, NAMES[i]);
		if (sd_exists(from) && sd_copy(from, to) == 0)
			++copied;
	}
	{
		DIR *d = opendir("sd:/Project+");
		struct dirent *e;
		while (d && (e = readdir(d)) != NULL)
			if (wanted(e->d_name)) {
				snprintf(from, sizeof(from), "Project+/%s", e->d_name);
				snprintf(to, sizeof(to), "%s/%s", dir, e->d_name);
				if (sd_copy(from, to) == 0)
					++copied;
			}
		if (d)
			closedir(d);
	}
	snprintf(to, sizeof(to), "%s/boot.txt", dir);
	if (sd_exists("Project+/pf/ppwnet/boot.txt") && sd_copy("Project+/pf/ppwnet/boot.txt", to) == 0)
		++copied;
	for (i = 1; i <= 2; ++i) {
		static const char *const f[] = {"manifest.json", "installed.txt"};
		unsigned k;
		for (k = 0; k < 2; ++k) {
			snprintf(from, sizeof(from), "Project+/pf/ppwnet/slot%u/%s", i, f[k]);
			snprintf(to, sizeof(to), "%s/slot%u_%s", dir, i, f[k]);
			if (sd_exists(from) && sd_copy(from, to) == 0)
				++copied;
		}
	}
	/* ppw_net.json without its secrets */
	n = sd_read("Project+/ppw_net.json", buf, sizeof(buf) - 256);
	if (n > 0) {
		uint32_t len = (uint32_t)n;
		static const char *const secret[] = {"playKey", "uid"};
		for (i = 0; i < 2 && len; ++i) {
			char probe[24];
			JsonSpan v;
			snprintf(probe, sizeof(probe), "%s", secret[i]);
			if (json_get((JsonSpan){buf, len}, probe, &v) == 0)
				len = card_config_set(buf, len, sizeof(buf), probe, "\"<REDACTED>\"");
		}
		snprintf(to, sizeof(to), "%s/ppw_net.redacted.json", dir);
		if (len && sd_write(to, buf, len) == 0)
			++copied;
	}
	/* the summary */
	sd_status(&st);
	n = 0;
	n += snprintf(buf + n, sizeof(buf) - n, "Peak+ launcher %s\n", PEAKPLUS_VERSION);
	n += snprintf(buf + n, sizeof(buf) - n, "Peak+: %s (%s)\n", st.peak_version[0] ? st.peak_version : "unknown",
		      st.running ? (st.running == 1 ? "slot 1" : "slot 2") : "the hand-installed files");
	n += snprintf(buf + n, sizeof(buf) - n, "Brawl Online: %s\nProject+: %s\n", st.bo_version[0] ? st.bo_version : "?",
		      st.pplus_version[0] ? st.pplus_version : "?");
	for (i = 0; i < 2; ++i)
		n += snprintf(buf + n, sizeof(buf) - n, "slot %u: %s serial %u (PPS1 %u)\n", i + 1,
			      st.slot_valid[i] ? st.slot[i].version : "-", st.slot_valid[i] ? st.slot[i].serial : 0,
			      st.slot_valid[i] ? st.slot[i].pps1 : 0);
	n += snprintf(buf + n, sizeof(buf) - n, "boot.txt: %s serial %u slot %u confirmed %u reached %u fail %u/%u bad %u\n",
		      st.boot.present ? "present" : "absent", st.boot.serial, st.boot.slot, st.boot.confirmed,
		      st.boot.reached, st.boot.fail_serial, st.boot.fail_count, st.boot.bad);
	n += snprintf(buf + n, sizeof(buf) - n, "updates: %s, channel %s, %s\n", st.updates_on ? "on" : "off", st.channel,
		      st.url[0] ? st.url : "(no updateUrl)");
	n += snprintf(buf + n, sizeof(buf) - n, "ppw_net.json: %s; PPS1.rel: %s; Project+ launcher: %s\n",
		      st.have_config ? "present" : "MISSING", st.have_pps1 ? "present" : "MISSING",
		      st.have_pplus_launcher ? st.pplus_launcher : "not found");
	snprintf(line, sizeof(line), "files copied: %d\n", copied);
	n += snprintf(buf + n, sizeof(buf) - n, "%s", line);
	snprintf(to, sizeof(to), "%s/health_check.txt", dir);
	if (sd_write(to, buf, (uint32_t)n) != 0)
		return -1;
	return copied + 1;
}
