/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * net.h: the network (libogc's) and one plain-HTTP GET at a time, with the updater's URL rule and
 * request (online/update.h): a url is relative to the updateUrl, or a full http:// one.
 */
#ifndef LAUNCHER_NET_H
#define LAUNCHER_NET_H
#include <stdint.h>
/* The network up (it tries for about 15 s): 0 when it is. */
int net_start(void);
void net_stop(void);
/* GET into buf (NUL-terminated): its length, or -1 (why in err). */
int http_get_mem(const char *base, const char *ref, char *buf, uint32_t cap, char *err, uint32_t errcap);
/* GET into path (from the card's root) through path.tmp, which must come out `size` bytes with this
 * SHA-256 before it replaces path. `progress` is told the bytes so far. 0 when done. */
int http_get_file(const char *base, const char *ref, const char *path, uint32_t size, const uint8_t sha256[32],
		  void (*progress)(uint32_t done, uint32_t size), char *err, uint32_t errcap);
#endif
