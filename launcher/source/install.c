/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * install.c: see install.h.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "card.h"
#include "install.h"
#include "net.h"
#include "sd.h"
#include "update_key.h"
#include "update_slots.h"
#include "json.h"
#include "crypto/sha256.h"

Inst inst;

static char manifest[UPD_MANIFEST_MAX + 1];
static uint32_t manifest_len;
static uint8_t sig[64];
static char card_text[CARD_JSON_MAX + 1];
static uint32_t card_len;
static CardStatus st;

#define PPLUS_JSON_MAX (2u << 20) /* pplus.json: about 180 bytes a file */

static void doing(const char *what)
{
	snprintf(inst.doing, sizeof(inst.doing), "%s", what);
	inst.done = inst.size = 0;
}

static void progress(uint32_t done, uint32_t size)
{
	inst.done = done;
	inst.size = size;
}

static int fail(const char *why)
{
	snprintf(inst.error, sizeof(inst.error), "%s", why);
	inst.state = INST_FAILED;
	return -1;
}

static int same_hash(const char *path, uint32_t size, const uint8_t sha256[32])
{
	uint32_t n;
	uint8_t h[32];
	return sd_hash(path, &n, h) == 0 && n == size && memcmp(h, sha256, 32) == 0;
}

/* A pinned file (size and hash) into memory. */
static int get_pinned(const CardRef *ref, char *buf, uint32_t cap, uint32_t *len)
{
	char err[160];
	uint8_t h[32];
	PpwSha256 sha;
	const int n = http_get_mem(st.url, ref->url, buf, cap, err, sizeof(err));
	if (n < 0)
		return fail(err);
	ppw_sha256_init(&sha);
	ppw_sha256_update(&sha, buf, (uint32_t)n);
	ppw_sha256_final(&sha, h);
	if ((uint32_t)n != ref->size || memcmp(h, ref->sha256, 32) != 0)
		return fail("a file the release names came back different: not installed");
	*len = (uint32_t)n;
	return 0;
}

/* The PPS1 the card holds, as far as it can be told: the card.json one when the hash matches, else
 * the newest one a release that booted here needed (it ran, so PPS1 is at least that). */
static uint32_t pps1_on_card(void)
{
	CardFile f;
	uint32_t i, best = 0;
	if (inst.have_card)
		for (i = 0; card_entry(card_text, card_len, i, 0, &f) == 0; ++i)
			if (f.group == CARD_PPS1 && same_hash(f.path, f.size, f.sha256))
				return f.api;
	for (i = 0; i < 2; ++i)
		if (st.slot_valid[i] && st.slot[i].pps1 > best)
			best = st.slot[i].pps1;
	return best;
}

void inst_check(void)
{
	char err[160], ref[64];
	uint32_t installed = 0, i, pps1_offer = 0;
	int pps1_differs = 0;
	int n;
	CardFile f;
	memset(&inst, 0, sizeof(inst));
	inst.state = INST_BUSY;
	sd_status(&st);
	if (!st.url[0]) {
		fail("ppw_net.json's updateUrl is empty, so there is nowhere to check.");
		return;
	}
	doing("Connecting to the internet");
	if (net_start() != 0) {
		fail("The Wii couldn't connect to the internet. Check its connection in Wii Settings > Internet.");
		return;
	}
	doing("Checking for updates");
	snprintf(ref, sizeof(ref), "%s/manifest.json", st.channel);
	n = http_get_mem(st.url, ref, manifest, sizeof(manifest), err, sizeof(err));
	if (n <= 0) {
		fail(err);
		return;
	}
	manifest_len = (uint32_t)n;
	{
		char s[65];
		snprintf(ref, sizeof(ref), "%s/manifest.sig", st.channel);
		n = http_get_mem(st.url, ref, s, sizeof(s), err, sizeof(err));
		if (n != 64) {
			fail(n < 0 ? err : "manifest.sig is not 64 bytes");
			return;
		}
		memcpy(sig, s, 64);
	}
	for (i = 0; i < 2; ++i)
		if (st.slot_valid[i] && st.slot[i].serial > installed)
			installed = st.slot[i].serial;
	/* PPS1 is judged below, with card.json's */
	inst.verdict = upd_manifest_check(manifest, manifest_len, sig, UPDATE_PUBLIC_KEY, st.channel, installed,
					  st.boot.bad, 0xffffffffu, &inst.man);
	if (inst.verdict == UPD_BAD_SIGNATURE || inst.verdict == UPD_BAD_MANIFEST || inst.verdict == UPD_OTHER_CHANNEL) {
		fail(inst.verdict == UPD_BAD_SIGNATURE ? "The update server's answer is not signed with Peak+'s key: ignored."
						       : "The update server's manifest isn't one this launcher reads.");
		return;
	}
	{
		CardRef card;
		JsonSpan obj = {manifest, manifest_len};
		if (card_ref(obj, "card", &card) == 0) {
			doing("Reading the release's file list");
			if (get_pinned(&card, card_text, sizeof(card_text), &card_len) != 0)
				return;
			if (card_info(card_text, card_len, &inst.card) != 0) {
				fail("The release's file list (card.json) isn't one this launcher reads.");
				return;
			}
			inst.have_card = 1;
			for (i = 0;; ++i) {
				const int r = card_entry(card_text, card_len, i, 0, &f);
				if (r == 1)
					break;
				if (r != 0) {
					fail("The release's file list names a file it may not write: nothing installed.");
					return;
				}
				if (f.group == CARD_PPS1) {
					pps1_offer = f.api;
					pps1_differs = !same_hash(f.path, f.size, f.sha256);
				} else if (!same_hash(f.path, f.size, f.sha256))
					inst.need_launcher = 1;
			}
			/* PPS1.rel is the boot plugin: replaced only when it is missing or the release needs a
			 * newer one, never for a rebuild that differs in its bytes alone */
			if (pps1_differs && pps1_offer && (!st.have_pps1 || inst.man.pps1 > pps1_on_card()))
				inst.need_pps1 = 1;
			if (inst.card.pplus[0] && strcmp(inst.card.pplus, st.pplus_version) != 0)
				inst.need_pplus = 1;
		}
	}
	if (inst.verdict == UPD_TAKE) {
		const uint32_t pps1 = inst.need_pps1 ? pps1_offer : pps1_on_card();
		if (inst.man.pps1 > pps1)
			inst.blocked_pps1 = 1;
		else
			inst.need_release = 1;
	}
	inst.checked = 1;
	if (inst.need_release)
		snprintf(inst.summary[0], sizeof(inst.summary[0]), "Peak+ %s is ready to install (Brawl Online %s).",
			 inst.man.version, inst.man.brawl_online[0] ? inst.man.brawl_online : "?");
	else if (inst.blocked_pps1)
		snprintf(inst.summary[0], sizeof(inst.summary[0]), "Peak+ %s needs a newer PPS1.rel: see the README.",
			 inst.man.version);
	else if (inst.verdict == UPD_MARKED_BAD)
		snprintf(inst.summary[0], sizeof(inst.summary[0]), "Peak+ %s failed to start twice here: not installed.",
			 inst.man.version);
	else
		snprintf(inst.summary[0], sizeof(inst.summary[0]), "Peak+ is up to date (%s).",
			 st.peak_version[0] ? st.peak_version : inst.man.version);
	{
		char parts[80] = "";
		if (inst.need_pps1)
			strcat(parts, "PPS1.rel, ");
		if (inst.need_pplus)
			strcat(parts, "Project+, ");
		if (inst.need_launcher)
			strcat(parts, "this launcher, ");
		if (parts[0]) {
			parts[strlen(parts) - 2] = 0;
			snprintf(inst.summary[1], sizeof(inst.summary[1]), "Also to update: %s.", parts);
		}
	}
	if (inst.need_pplus)
		snprintf(inst.summary[2], sizeof(inst.summary[2]), "Project+ %s is on the card; Peak+ was tested on %s.",
			 st.pplus_version[0] ? st.pplus_version : "(unknown)", inst.card.pplus);
	inst.state = INST_CHECKED;
}

int inst_anything(void)
{
	return inst.checked && (inst.need_release || inst.need_pps1 || inst.need_launcher || inst.need_pplus);
}

static int get_file(const CardFile *f, const char *what)
{
	char err[200];
	doing(what);
	if (http_get_file(st.url, f->url, f->path, f->size, f->sha256, progress, err, sizeof(err)) != 0)
		return fail(err);
	return 0;
}

static int install_pps1(void)
{
	CardFile f;
	uint32_t i;
	for (i = 0; card_entry(card_text, card_len, i, 0, &f) == 0; ++i) {
		if (f.group != CARD_PPS1 || same_hash(f.path, f.size, f.sha256))
			continue;
		if (sd_exists(f.path))
			sd_copy(f.path, "Project+/pf/ppwnet/backup/PPS1.rel"); /* the one it replaces, out of pf/plugins */
		if (get_file(&f, "Installing PPS1.rel") != 0)
			return -1;
		inst.installed_pps1 = 1;
	}
	return 0;
}

static void slot_path(char *out, uint32_t cap, int slot, const char *name)
{
	snprintf(out, cap, "Project+/pf/ppwnet/slot%d/%s", slot, name);
}

/* online/wii/update.cpp decide/finish: the slot that did not run last, its installed.txt removed
 * first (the slot is invalid until it is written again, last). */
static int install_release(void)
{
	char path[96], text[600], what[80];
	UpdInstalled in;
	int target, k;
	uint32_t n;
	if (st.boot.slot)
		target = st.boot.slot == 1 ? 2 : 1;
	else
		target = !st.slot_valid[0] ? 1 : !st.slot_valid[1] ? 2 : st.slot[0].serial <= st.slot[1].serial ? 1 : 2;
	slot_path(path, sizeof(path), target, "installed.txt");
	{
		char full[160];
		sd_full(path, full, sizeof(full));
		remove(full);
	}
	for (k = 0; k < UPD_ALL; ++k) {
		CardFile f;
		memset(&f, 0, sizeof(f));
		slot_path(f.path, sizeof(f.path), target, upd_file_name(k));
		f.size = inst.man.size[k];
		memcpy(f.sha256, inst.man.sha256[k], 32);
		snprintf(f.url, sizeof(f.url), "%s", inst.man.url[k]);
		snprintf(what, sizeof(what), "Installing Peak+ %s: %s", inst.man.version, upd_file_name(k));
		if (get_file(&f, what) != 0)
			return -1;
	}
	slot_path(path, sizeof(path), target, "manifest.json");
	if (sd_write(path, manifest, manifest_len) != 0)
		return fail("could not write the slot's manifest.json");
	slot_path(path, sizeof(path), target, "manifest.sig");
	if (sd_write(path, sig, 64) != 0)
		return fail("could not write the slot's manifest.sig");
	memset(&in, 0, sizeof(in));
	in.serial = inst.man.serial;
	in.pps1 = inst.man.pps1;
	snprintf(in.version, sizeof(in.version), "%s", inst.man.version);
	for (k = 0; k < UPD_FILES; ++k) {
		in.size[k] = inst.man.size[k];
		memcpy(in.sha256[k], inst.man.sha256[k], 32);
	}
	n = upd_installed_format(&in, text, sizeof(text));
	n = n ? upd_installed_add_chat(text, n, sizeof(text), inst.man.size[UPD_CHAT], inst.man.sha256[UPD_CHAT]) : 0;
	slot_path(path, sizeof(path), target, "installed.txt");
	if (!n || sd_write(path, text, n) != 0)
		return fail("could not write the slot's installed.txt");
	inst.installed_release = 1;
	return 0;
}

/* pplus.json's "files", one entry at a time without rescanning from the start (it can list thousands):
 * after each entry the comma before the next is overwritten with '[', so the rest reads as an array of
 * its own. The list is a private copy. 0 an entry, 1 the end, -1 not a list. */
static int pplus_next(JsonSpan *rest, JsonSpan *entry)
{
	const char *p, *end = rest->p + rest->n;
	if (json_item(*rest, 0, entry) != 0)
		return 1;
	for (p = entry->p + entry->n; p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'); ++p)
		;
	if (p >= end)
		return -1;
	if (*p == ']') {
		rest->n = 0;
		rest->p = p;
		return 0;
	}
	if (*p != ',')
		return -1;
	*(char *)p = '[';
	rest->n = (uint32_t)(end - p);
	rest->p = p;
	return 0;
}

static int install_pplus(void)
{
	char *list = malloc(PPLUS_JSON_MAX + 1), *copy = NULL;
	char what[120], backup[CARD_PATH_MAX + 64];
	uint32_t len, count = 0, total = 0;
	JsonSpan files, rest, e;
	CardFile f;
	int r;
	if (!list)
		return fail("no memory for Project+'s file list");
	doing("Reading Project+'s file list");
	if (get_pinned(&inst.card.pplus_ref, list, PPLUS_JSON_MAX + 1, &len) != 0)
		goto out;
	copy = malloc(len + 1);
	if (!copy || json_get((JsonSpan){list, len}, "files", &files) != 0) {
		fail("Project+'s file list isn't one this launcher reads.");
		goto out;
	}
	/* every entry checked before anything is written */
	memcpy(copy, list, len + 1);
	rest = (JsonSpan){copy + (files.p - list), files.n};
	while (rest.n && (r = pplus_next(&rest, &e)) == 0) {
		if (card_entry_parse(e, 1, &f) != 0) {
			fail("Project+'s file list names a file it may not write: nothing installed.");
			goto out;
		}
		++total;
	}
	if (rest.n && r != 1) {
		fail("Project+'s file list isn't one this launcher reads.");
		goto out;
	}
	memcpy(copy, list, len + 1);
	rest = (JsonSpan){copy + (files.p - list), files.n};
	while (rest.n && pplus_next(&rest, &e) == 0) {
		card_entry_parse(e, 1, &f);
		++count;
		snprintf(what, sizeof(what), "Checking Project+ %s: file %u of %u", inst.card.pplus, count, total);
		doing(what);
		progress(count, total);
		if (same_hash(f.path, f.size, f.sha256))
			continue;
		if (sd_exists(f.path)) {
			/* the file it replaces, kept */
			snprintf(backup, sizeof(backup), "peakplus_backup/pplus-%s/%s",
				 st.pplus_version[0] ? st.pplus_version : "old", f.path);
			if (!sd_exists(backup))
				sd_copy(f.path, backup);
		}
		snprintf(what, sizeof(what), "Installing Project+ %s: file %u of %u", inst.card.pplus, count, total);
		if (get_file(&f, what) != 0)
			goto out;
	}
	inst.installed_pplus = 1;
out:
	free(copy);
	free(list);
	return inst.installed_pplus ? 0 : -1;
}

static int install_launcher(void)
{
	CardFile f, dol;
	uint32_t i;
	int have_dol = 0;
	/* Project+'s launcher where ours goes (a copy someone made of it): kept, for Play */
	if (sd_exists(LAUNCHER_HOME "boot.dol") && !sd_exists(LAUNCHER_HOME "pplus_launcher.dol") &&
	    !sd_contains(LAUNCHER_HOME "boot.dol", LAUNCHER_MARK))
		sd_copy(LAUNCHER_HOME "boot.dol", LAUNCHER_HOME "pplus_launcher.dol");
	/* the Homebrew Channel starts a boot.elf there before boot.dol: moved aside */
	if (sd_exists(LAUNCHER_HOME "boot.elf") && !sd_exists(LAUNCHER_HOME "pplus_launcher.elf"))
		rename("sd:/" LAUNCHER_HOME "boot.elf", "sd:/" LAUNCHER_HOME "pplus_launcher.elf");
	for (i = 0; card_entry(card_text, card_len, i, 0, &f) == 0; ++i) {
		if (f.group != CARD_LAUNCHER || same_hash(f.path, f.size, f.sha256))
			continue;
		if (strcmp(f.path + strlen(LAUNCHER_HOME), "boot.dol") == 0) {
			dol = f; /* last */
			have_dol = 1;
			continue;
		}
		if (get_file(&f, "Updating this launcher") != 0)
			return -1;
	}
	if (have_dol && get_file(&dol, "Updating this launcher") != 0)
		return -1;
	{
		char mark[64];
		const int n = snprintf(mark, sizeof(mark), "launcher %s\n", inst.card.launcher);
		sd_write(LAUNCHER_HOME "peakplus.txt", mark, (uint32_t)n);
	}
	inst.installed_launcher = 1;
	return 0;
}

void inst_install(void)
{
	inst.state = INST_BUSY;
	inst.error[0] = 0;
	if (inst.need_pps1 && install_pps1() != 0)
		return;
	if (inst.need_release && install_release() != 0)
		return;
	if (inst.need_pplus && install_pplus() != 0)
		return;
	if (inst.need_launcher && install_launcher() != 0)
		return;
	inst.need_pps1 = inst.need_release = inst.need_pplus = inst.need_launcher = 0;
	doing("Done");
	inst.state = INST_DONE;
}
