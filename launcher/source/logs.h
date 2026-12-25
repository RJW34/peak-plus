/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * logs.h: Collect logs. Copies Peak+'s logs, boot record and slot files into a new folder,
 * sd:/peakplus_logs/<n>/, with a summary (health_check.txt) and ppw_net.json with its playKey and uid
 * replaced (ppw_net.redacted.json): the same set tools/collect_logs.ps1 zips on a PC. Never copies
 * the playKey, the uid or chat-identity.key.
 */
#ifndef LAUNCHER_LOGS_H
#define LAUNCHER_LOGS_H
/* The folder's name into out ("peakplus_logs/3"); the number of files copied, -1 on failure. */
int logs_collect(char *out, unsigned cap);
#endif
