/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * peak.c: see peak.h.
 */
#include <gccore.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "peak.h"
#include "card.h"
#include "install.h"
#include "logs.h"
#include "sd.h"

const char peak_launcher_mark[] __attribute__((used)) = LAUNCHER_MARK;

/* the news check (network thread) and the Update screen both use inst: one at a time */
static mutex_t lock = LWP_MUTEX_NULL;

static void take(void)
{
	if (lock == LWP_MUTEX_NULL)
		LWP_MutexInit(&lock, false);
	LWP_MutexLock(lock);
}

void peak_status(char *out, uint32_t cap)
{
	static CardStatus st;
	sd_status(&st);
	if (!st.peak_version[0])
		snprintf(out, cap, "Peak+ is not installed on this SD card.");
	else
		snprintf(out, cap, "Peak+ %s  -  Brawl Online %s", st.peak_version, st.bo_version[0] ? st.bo_version : "?");
}

void peak_news(char *out, uint32_t cap)
{
	char status[96];
	peak_status(status, sizeof(status));
	take();
	inst_check();
	if (inst.state != INST_CHECKED)
		snprintf(out, cap, "%s", status);
	else
		snprintf(out, cap, "%s  -  %s%s%s", status,
			 inst_anything() ? "An update is ready: open Update." : "Up to date.",
			 inst.have_card && inst.card.news[0] ? "  -  " : "", inst.have_card ? inst.card.news : "");
	LWP_MutexUnlock(lock);
}

static volatile int worker_done;

static void *worker(void *arg)
{
	(void)arg;
	take();
	inst_check();
	if (inst.state == INST_CHECKED && inst_anything())
		inst_install();
	LWP_MutexUnlock(lock);
	worker_done = 1;
	return NULL;
}

int peak_update(void (*show)(const char *doing, float progress), char *result, uint32_t result_cap)
{
	char doing[160];
	lwp_t thread;
	static u8 stack[32 * 1024] __attribute__((aligned(32)));
	worker_done = 0;
	inst.doing[0] = 0;
	inst.done = inst.size = 0;
	if (LWP_CreateThread(&thread, worker, NULL, stack, sizeof(stack), 40) != 0) {
		snprintf(result, result_cap, "Peak+: the update could not start.");
		return 0;
	}
	while (!worker_done) {
		snprintf(doing, sizeof(doing), "Peak+: %s", inst.doing[0] ? inst.doing : "Checking for updates");
		show(doing, inst.size ? (float)inst.done / (float)inst.size : 0.0f);
		usleep(50 * 1000);
	}
	LWP_JoinThread(thread, NULL);
	if (inst.state == INST_FAILED)
		snprintf(result, result_cap, "Peak+: %s", inst.error);
	else if (inst.state == INST_DONE)
		snprintf(result, result_cap, "%s%s%s", inst.installed_release ? "Peak+ " : "Peak+ updated.",
			 inst.installed_release ? inst.man.version : "",
			 inst.installed_launcher ? (inst.installed_release ? " installed. Restart the launcher to use its new version."
									   : " Restart the launcher to use its new version.")
						 : (inst.installed_release ? " installed." : ""));
	else
		snprintf(result, result_cap, "%s", inst.summary[0][0] ? inst.summary[0] : "Peak+ is up to date.");
	return inst.installed_launcher;
}

void peak_collect_logs(char *out, uint32_t cap)
{
	char folder[64];
	const int n = logs_collect(folder, sizeof(folder));
	if (n < 0)
		snprintf(out, cap, "Couldn't collect the logs (is the SD card locked or full?).");
	else
		snprintf(out, cap, "%d file%s copied to sd:/%s (account details removed).", n, n == 1 ? "" : "s", folder);
}
