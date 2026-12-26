/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * peak.h: what Project+'s launcher screens ask of Peak+. The news line (Peak+'s status and the news
 * its release carries), the Update screen's Peak+ step, and Collect logs. All of it runs on the
 * launcher's work threads, never the drawing thread.
 */
#ifndef PEAKPLUS_PEAK_H
#define PEAKPLUS_PEAK_H
#ifdef __cplusplus
extern "C" {
#endif
#include <stdint.h>

/* In every build of this launcher (card.h LAUNCHER_MARK): the boot updater tells it apart from
 * Project+'s own launcher by it. */
extern const char peak_launcher_mark[];

/* "Peak+ v0.6.1 · Brawl Online 0.2.75" from what is on the card (no network). */
void peak_status(char *out, uint32_t cap);
/* The update check (network up): the status, whether Peak+ is up to date, and the release's news. */
void peak_news(char *out, uint32_t cap);

/* The Update screen's Peak+ step: check, then install what is out of date, telling `show` what it is
 * doing and how far (0 to 1) as it goes. The result line goes to `result`. 1 when this launcher itself
 * was replaced (it runs the new one after a restart), else 0. */
int peak_update(void (*show)(const char *doing, float progress), char *result, uint32_t result_cap);

/* Collect logs: the line to show. */
void peak_collect_logs(char *out, uint32_t cap);

#ifdef __cplusplus
}
#endif
#endif
