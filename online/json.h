/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * json.h: just enough JSON for mm's messages, with no libc beyond memcpy/strlen (the Wii plugin
 * has no stdio). The writer appends to a fixed buffer; the reader works on spans of the
 * received text without copying or allocating.
 */
#ifndef PPW_JSON_H
#define PPW_JSON_H

#include <stdint.h>

typedef struct {
	char *buf;
	uint32_t cap, len;
	int overflow;
} JsonOut;

void jo_init(JsonOut *o, char *buf, uint32_t cap);
void jo_raw(JsonOut *o, const char *text);
void jo_str(JsonOut *o, const char *text); /* quoted and escaped */
void jo_u32(JsonOut *o, uint32_t v);
/* "key": (with a leading comma unless it is the object's first) */
void jo_key(JsonOut *o, const char *key, int first);

typedef struct {
	const char *p;
	uint32_t n;
} JsonSpan;

/* The value of `key` in the object `obj`. 0 when found. */
int json_get(JsonSpan obj, const char *key, JsonSpan *value);
/* Key `index` of the object `obj` (its text between the quotes, unescaped as it is). 0 when found. */
int json_key(JsonSpan obj, uint32_t index, JsonSpan *key);
/* Item `index` of the array `arr`. 0 when found. */
int json_item(JsonSpan arr, uint32_t index, JsonSpan *value);
/* A string value, unescaped into out (NUL-terminated, cut to cap). 0 when it is a string. */
int json_string(JsonSpan v, char *out, uint32_t cap);
int json_bool(JsonSpan v, int *out);
int json_u32(JsonSpan v, uint32_t *out);
int json_is_null(JsonSpan v);

#endif
