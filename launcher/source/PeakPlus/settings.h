/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * settings.h: Peak+'s own settings, in Project+/ppw_net.json, for the Settings screen. Only the keys
 * listed here change; everything else in the file (the account above all) is left as it was, and a
 * setting at its default that the file does not name stays out of it.
 */
#ifndef PEAKPLUS_SETTINGS_H
#define PEAKPLUS_SETTINGS_H
#ifdef __cplusplus
extern "C" {
#endif

enum { PEAK_ONOFF = 0, PEAK_FRAMES, PEAK_CHANNEL };

int peak_settings_count(void);
const char *peak_setting_label(int i);
const char *peak_setting_help(int i);
int peak_setting_kind(int i);
/* Read ppw_net.json: 0 when there is one (no account on the card: -1, and nothing can be saved). */
int peak_settings_load(void);
int peak_setting_value(int i);
void peak_setting_set(int i, int value);
/* Write the changes back (the old file kept once in pf/ppwnet/backup/): 0 when done or nothing
 * changed, -1 when the file changed underneath or could not be written. */
int peak_settings_save(void);

#ifdef __cplusplus
}
#endif
#endif
