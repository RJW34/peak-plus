/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * The Peak+ launcher: a Homebrew Channel app in apps/project+online/. Its home screen shows what is
 * installed and the release's news; Play starts Project+'s own launcher (which starts the game, and
 * Peak+ with it); Updates installs Peak+, PPS1.rel, the Project+ build Peak+ was tested on and this
 * launcher from the signed Peak+ release (install.c); Settings changes ppw_net.json's Peak+ options;
 * Collect logs gathers the logs into one folder to send. Wii Remote (pointed at the screen; 2 and 1
 * work as A and B), Classic Controller or GameCube controller.
 */
#include <gccore.h>
#include <ogc/lwp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wiiuse/wpad.h>
#include "chain.h"
#include "gfx.h"
#include "install.h"
#include "json.h"
#include "card.h"
#include "logs.h"
#include "sd.h"
#ifdef LAUNCHER_TESTSCRIPT
#include "testscript.h"
#endif

#define BG_TOP RGB(14, 22, 40)
#define BG_BOTTOM RGB(4, 8, 16)
#define PANEL RGB(22, 34, 58)
#define EDGE RGB(52, 74, 112)
#define TEXT RGB(232, 238, 246)
#define DIM RGB(150, 164, 188)
#define ACCENT RGB(60, 226, 160)
#define WARN RGB(255, 196, 80)
#define BAD RGB(255, 110, 110)

enum { K_UP = 1, K_DOWN = 2, K_LEFT = 4, K_RIGHT = 8, K_A = 16, K_B = 32, K_HOME = 64 };

/* In the file itself: how the installers tell this launcher apart from Project+'s (sd.h) */
const char launcher_mark[] __attribute__((used)) = LAUNCHER_MARK " " LAUNCHER_VERSION;

static CardStatus st;
static int sd_ok;
static char message[160];
static uint32_t message_color = TEXT;

static volatile int working; /* a background job (update check or install) is running */

static int keys(void)
{
	int k = 0;
#ifdef LAUNCHER_TESTSCRIPT
	if (ts_keys(!working, &k)) {
		WPAD_ScanPads();
		PAD_ScanPads();
		return k;
	}
#endif
	u32 w, c = 0;
	u16 g;
	WPADData *d;
	WPAD_ScanPads();
	PAD_ScanPads();
	w = WPAD_ButtonsDown(0);
	d = WPAD_Data(0);
	g = PAD_ButtonsDown(0);
	if (d && d->exp.type == WPAD_EXP_CLASSIC)
		c = w;
	if (w & WPAD_BUTTON_UP) k |= K_UP;
	if (w & WPAD_BUTTON_DOWN) k |= K_DOWN;
	if (w & WPAD_BUTTON_LEFT) k |= K_LEFT;
	if (w & WPAD_BUTTON_RIGHT) k |= K_RIGHT;
	if (w & (WPAD_BUTTON_A | WPAD_BUTTON_2)) k |= K_A;
	if (w & (WPAD_BUTTON_B | WPAD_BUTTON_1)) k |= K_B;
	if (w & WPAD_BUTTON_HOME) k |= K_HOME;
	if (c & WPAD_CLASSIC_BUTTON_UP) k |= K_UP;
	if (c & WPAD_CLASSIC_BUTTON_DOWN) k |= K_DOWN;
	if (c & WPAD_CLASSIC_BUTTON_LEFT) k |= K_LEFT;
	if (c & WPAD_CLASSIC_BUTTON_RIGHT) k |= K_RIGHT;
	if (c & WPAD_CLASSIC_BUTTON_A) k |= K_A;
	if (c & WPAD_CLASSIC_BUTTON_B) k |= K_B;
	if (c & WPAD_CLASSIC_BUTTON_HOME) k |= K_HOME;
	if (g & PAD_BUTTON_UP) k |= K_UP;
	if (g & PAD_BUTTON_DOWN) k |= K_DOWN;
	if (g & PAD_BUTTON_LEFT) k |= K_LEFT;
	if (g & PAD_BUTTON_RIGHT) k |= K_RIGHT;
	if (g & PAD_BUTTON_A) k |= K_A;
	if (g & PAD_BUTTON_B) k |= K_B;
	if (g & PAD_BUTTON_START) k |= K_HOME;
	{
		/* the GameCube stick, as a D-pad with repeat-free edges */
		static int last;
		const int y = PAD_StickY(0), x = PAD_StickX(0);
		const int now = y > 50 ? K_UP : y < -50 ? K_DOWN : x < -50 ? K_LEFT : x > 50 ? K_RIGHT : 0;
		if (now && now != last)
			k |= now;
		last = now;
	}
	return k;
}

static void say(uint32_t color, const char *fmt, const char *a)
{
	snprintf(message, sizeof(message), fmt, a);
	message_color = color;
}

/* ---- the frame around every screen ---- */

static void wrap(int x, int y, int w, int lines, const char *s, uint32_t c);

static void frame(const char *title)
{
	gfx_clear(BG_TOP, BG_BOTTOM);
	gfx_rect(0, 0, GFX_W, 4, ACCENT);
	if (title) {
		gfx_text(48, 36, title, TEXT, 2);
		gfx_rect(48, 72, GFX_W - 96, 2, EDGE);
	}
	gfx_text(48, GFX_H - 44, "Peak+ launcher " LAUNCHER_VERSION, DIM, 1);
	if (message[0])
		wrap(48, GFX_H - 82, GFX_W - 96, 2, message, message_color);
}

static void menu(const char *const *items, int n, int sel, int x, int y, int w)
{
	int i;
	for (i = 0; i < n; ++i) {
		const int iy = y + i * 40;
		if (i == sel) {
			gfx_rect(x, iy, w, 34, PANEL);
			gfx_frame(x, iy, w, 34, ACCENT);
			gfx_rect(x, iy, 4, 34, ACCENT);
		}
		gfx_text(x + 18, iy + 1, items[i], i == sel ? TEXT : DIM, 2);
	}
}

static void wrap(int x, int y, int w, int lines, const char *s, uint32_t c)
{
	const int per = w / 8;
	char row[96];
	int line = 0;
	while (*s && line < lines) {
		int n = (int)strlen(s), cut;
		const char *nl = strchr(s, '\n');
		if (nl && nl - s < n)
			n = (int)(nl - s);
		cut = n;
		if (cut > per) {
			cut = per;
			while (cut > 0 && s[cut] != ' ')
				--cut;
			if (cut == 0)
				cut = per;
		}
		if (cut > (int)sizeof(row) - 1)
			cut = sizeof(row) - 1;
		memcpy(row, s, cut);
		row[cut] = 0;
		gfx_text(x, y + line * 18, row, c, 1);
		s += cut;
		while (*s == ' ' || *s == '\n')
			++s;
		++line;
	}
}

/* ---- background work: one thread at a time ---- */

static lwp_t worker = LWP_THREAD_NULL;

static void *run_check(void *arg) { inst_check(); working = 0; return NULL; }
static void *run_install(void *arg) { inst_install(); working = 0; return NULL; }

static void start(void *(*fn)(void *))
{
	if (working)
		return;
	if (worker != LWP_THREAD_NULL)
		LWP_JoinThread(worker, NULL);
	working = 1;
	if (LWP_CreateThread(&worker, fn, NULL, NULL, 64 * 1024, 60) != 0) {
		worker = LWP_THREAD_NULL;
		working = 0;
	}
}

/* ---- Home ---- */

static void status_panel(int x, int y, int w)
{
	char line[96];
	gfx_rect(x, y, w, 148, PANEL);
	gfx_frame(x, y, w, 148, EDGE);
	if (!sd_ok) {
		gfx_text(x + 14, y + 14, "No SD card found.", BAD, 1);
		return;
	}
	snprintf(line, sizeof(line), "Peak+         %s", st.peak_version[0] ? st.peak_version : "not installed");
	gfx_text(x + 14, y + 12, line, st.peak_version[0] ? TEXT : BAD, 1);
	snprintf(line, sizeof(line), "Brawl Online  %s", st.bo_version[0] ? st.bo_version : "?");
	gfx_text(x + 14, y + 32, line, TEXT, 1);
	snprintf(line, sizeof(line), "Project+      %s", st.pplus_version[0] ? st.pplus_version : "?");
	gfx_text(x + 14, y + 52, line, TEXT, 1);
	if (st.have_config) {
		snprintf(line, sizeof(line), "Account       %s", st.code[0] ? st.code : "(no connect code)");
		gfx_text_fit(x + 14, y + 72, w - 28, line, TEXT, 1);
		if (st.name[0]) {
			snprintf(line, sizeof(line), "              %s", st.name);
			gfx_text_fit(x + 14, y + 90, w - 28, line, DIM, 1);
		}
	} else
		gfx_text(x + 14, y + 72, "Account       not set up", BAD, 1);
	/* the update state */
	if (working || inst.state == INST_BUSY)
		gfx_text_fit(x + 14, y + 120, w - 28, inst.doing[0] ? inst.doing : "Checking for updates", DIM, 1);
	else if (inst.state == INST_FAILED)
		gfx_text_fit(x + 14, y + 120, w - 28, "Couldn't check: see Updates", WARN, 1);
	else if (inst.state == INST_DONE)
		gfx_text_fit(x + 14, y + 120, w - 28, "Updated: see Updates", ACCENT, 1);
	else if (inst.checked)
		gfx_text_fit(x + 14, y + 120, w - 28, inst_anything() ? "An update is ready: open Updates" : "Up to date",
			     inst_anything() ? ACCENT : DIM, 1);
	else if (!st.updates_on)
		gfx_text(x + 14, y + 120, "Automatic updates are off", DIM, 1);
}

/* ---- Updates ---- */

static void screen_updates(void)
{
	static const char *const items_install[] = {"Install", "Check again", "Back"};
	static const char *const items_check[] = {"Check again", "Back"};
	static const char *const items_back[] = {"Back"};
	int sel = 0;
	if (!inst.checked && !working)
		start(run_check);
	for (;;) {
		const int k = keys();
		const int busy = working;
		const char *const *items;
		int n;
		char line[120];
		if (busy) {
			items = items_back;
			n = 0;
		} else if (inst.state == INST_DONE) {
			items = items_back;
			n = 1;
		} else if (inst_anything() && inst.state != INST_FAILED) {
			items = items_install;
			n = 3;
		} else {
			items = items_check;
			n = 2;
		}
		if (sel >= n)
			sel = n ? n - 1 : 0;
		if ((k & K_UP) && sel > 0) --sel;
		if ((k & K_DOWN) && sel < n - 1) ++sel;
		if ((k & K_B) && !busy)
			return;
		if ((k & K_A) && n) {
			const char *it = items[sel];
			if (strcmp(it, "Back") == 0)
				return;
			if (strcmp(it, "Check again") == 0)
				start(run_check);
			if (strcmp(it, "Install") == 0)
				start(run_install);
			sel = 0;
		}
		frame("Updates");
		if (busy || inst.state == INST_BUSY) {
			gfx_text_fit(48, 100, GFX_W - 96, inst.doing, TEXT, 1);
			if (inst.size) {
				const int w = GFX_W - 96;
				gfx_frame(48, 130, w, 18, EDGE);
				gfx_rect(50, 132, (int)((uint64_t)(w - 4) * inst.done / inst.size), 14, ACCENT);
				snprintf(line, sizeof(line), "%u of %u KB", inst.done / 1024, inst.size / 1024);
				gfx_text(48, 156, line, DIM, 1);
			}
			gfx_text(48, 200, "Don't turn off the Wii or take out the SD card.", WARN, 1);
		} else if (inst.state == INST_FAILED) {
			wrap(48, 100, GFX_W - 96, 4, inst.error, BAD);
			gfx_text(48, 180, "Nothing was changed that would stop Peak+ from starting.", DIM, 1);
		} else if (inst.state == INST_DONE) {
			int y = 100;
			if (inst.installed_release) {
				snprintf(line, sizeof(line), "Peak+ %s is installed. It starts with Project+ from now on.", inst.man.version);
				gfx_text_fit(48, y, GFX_W - 96, line, ACCENT, 1);
				y += 22;
			}
			if (inst.installed_pps1) {
				gfx_text(48, y, "PPS1.rel is updated.", ACCENT, 1);
				y += 22;
			}
			if (inst.installed_pplus) {
				snprintf(line, sizeof(line), "Project+ %s is installed.", inst.card.pplus);
				gfx_text(48, y, line, ACCENT, 1);
				y += 22;
			}
			if (inst.installed_launcher) {
				gfx_text(48, y, "This launcher is updated: the new one opens next time.", ACCENT, 1);
				y += 22;
			}
			(void)y;
		} else if (inst.checked) {
			int i, y = 100;
			for (i = 0; i < 3; ++i)
				if (inst.summary[i][0]) {
					gfx_text_fit(48, y, GFX_W - 96, inst.summary[i], i ? DIM : TEXT, 1);
					y += 22;
				}
			if (inst.man.notes[0]) {
				gfx_text(48, y + 8, "Release notes", DIM, 1);
				wrap(48, y + 28, GFX_W - 96, 3, inst.man.notes, TEXT);
			}
		}
		if (n)
			menu(items, n, sel, 48, 290, 300);
		gfx_present();
	}
}

/* ---- Settings ---- */

typedef struct {
	const char *label, *key;
	int kind;  /* 0 on/off, 1 number 0-7, 2 channel */
	int def, value, file_has;
	const char *help;
} Setting;

static Setting settings[] = {
	{"Automatic updates", "update", 0, 1, 0, 0, "Peak+ checks for a new release each time Project+ starts."},
	{"Update channel", "channel", 2, 0, 0, 0, "stable: tested releases. beta: releases still being tested."},
	{"Ranked", "ranked", 0, 1, 0, 0, "Show Ranked in Brawl Online's online menu."},
	{"Chat", "chat", 0, 1, 0, 0, "Brawl Online's chat in the lobby (also off when Disable Chat is on)."},
	{"Low latency online", "lowLatency", 1, 3, 0, 0, "Frames of delay saved online: 3 is the tested default, 0 off."},
	{"Low latency offline", "lowLatencyOffline", 0, 0, 0, 0, "The same in offline matches (off by default)."},
};
#define NSET (int)(sizeof(settings) / sizeof(settings[0]))

static char cfg[8192];
static int cfg_len;

static void settings_load(void)
{
	int i;
	cfg_len = sd_read("Project+/ppw_net.json", cfg, sizeof(cfg) - 512);
	for (i = 0; i < NSET; ++i) {
		Setting *s = &settings[i];
		JsonSpan v;
		s->value = s->def;
		s->file_has = 0;
		if (cfg_len <= 0 || json_get((JsonSpan){cfg, (uint32_t)cfg_len}, s->key, &v) != 0)
			continue;
		s->file_has = 1;
		if (s->kind == 0) {
			int b;
			if (json_bool(v, &b) == 0)
				s->value = b;
		} else if (s->kind == 1) {
			uint32_t n;
			if (json_u32(v, &n) == 0 && n <= 7)
				s->value = (int)n;
		} else {
			char ch[16];
			s->value = json_string(v, ch, sizeof(ch)) == 0 && strcmp(ch, "beta") == 0;
		}
	}
}

static int settings_save(void)
{
	int i;
	uint32_t len;
	char again[8192];
	const int n = sd_read("Project+/ppw_net.json", again, sizeof(again));
	if (n != cfg_len || memcmp(again, cfg, n) != 0)
		return -1; /* changed under us */
	len = (uint32_t)cfg_len;
	for (i = 0; i < NSET && len; ++i) {
		const Setting *s = &settings[i];
		char value[16];
		if (s->value == s->def && !s->file_has)
			continue; /* the default, and the file does not name it: leave the file alone */
		if (s->kind == 0)
			snprintf(value, sizeof(value), "%s", s->value ? "true" : "false");
		else if (s->kind == 1)
			snprintf(value, sizeof(value), "%d", s->value);
		else
			snprintf(value, sizeof(value), "\"%s\"", s->value ? "beta" : "stable");
		len = card_config_set(cfg, len, sizeof(cfg), s->key, value);
	}
	if (!len)
		return -1;
	if (len == (uint32_t)cfg_len && memcmp(again, cfg, len) == 0)
		return 0;
	if (!sd_exists("Project+/pf/ppwnet/backup/ppw_net.json"))
		sd_write("Project+/pf/ppwnet/backup/ppw_net.json", again, (uint32_t)n);
	if (sd_write("Project+/ppw_net.json", cfg, len) != 0)
		return -1;
	cfg_len = (int)len;
	return 0;
}

static void screen_settings(void)
{
	int sel = 0, dirty = 0, i;
	settings_load();
	if (cfg_len <= 0) {
		say(WARN, "%s", "Peak+ isn't set up on this card yet (no ppw_net.json): see the Peak+ setup guide.");
		return;
	}
	for (;;) {
		const int k = keys();
		const int n = NSET + 1; /* and Save */
		if ((k & K_UP) && sel > 0) --sel;
		if ((k & K_DOWN) && sel < n - 1) ++sel;
		if (sel < NSET && (k & (K_LEFT | K_RIGHT | K_A))) {
			Setting *s = &settings[sel];
			if (s->kind == 1) {
				if ((k & K_LEFT) && s->value > 0) --s->value;
				if ((k & (K_RIGHT | K_A)) && s->value < 7) ++s->value;
			} else
				s->value = !s->value;
			dirty = 1;
		}
		if (sel == NSET && (k & K_A)) {
			if (settings_save() == 0) {
				say(ACCENT, "%s", "Settings saved. They take effect the next time Project+ starts.");
				sd_status(&st);
				return;
			}
			say(BAD, "%s", "Couldn't save the settings (the SD card is locked, full, or the file changed).");
		}
		if (k & K_B) {
			if (dirty)
				say(DIM, "%s", "Settings not saved.");
			return;
		}
		frame("Settings");
		for (i = 0; i < NSET; ++i) {
			const Setting *s = &settings[i];
			const int y = 96 + i * 34;
			char v[16];
			if (s->kind == 0)
				snprintf(v, sizeof(v), "%s", s->value ? "On" : "Off");
			else if (s->kind == 1)
				snprintf(v, sizeof(v), s->value ? "%d frames" : "Off", s->value);
			else
				snprintf(v, sizeof(v), "%s", s->value ? "beta" : "stable");
			if (i == sel) {
				gfx_rect(48, y - 4, GFX_W - 96, 28, PANEL);
				gfx_frame(48, y - 4, GFX_W - 96, 28, ACCENT);
			}
			gfx_text(64, y + 2, s->label, i == sel ? TEXT : DIM, 1);
			gfx_text(GFX_W - 64 - gfx_text_width(v, 1) - 24, y + 2, "<", DIM, 1);
			gfx_text(GFX_W - 64 - gfx_text_width(v, 1), y + 2, v, s->value == s->def ? TEXT : ACCENT, 1);
		}
		{
			const int y = 96 + NSET * 34 + 8;
			if (sel == NSET) {
				gfx_rect(48, y - 4, 160, 30, PANEL);
				gfx_frame(48, y - 4, 160, 30, ACCENT);
			}
			gfx_text(64, y + 2, "Save", sel == NSET ? TEXT : DIM, 1);
		}
		if (sel < NSET)
			wrap(48, 340, GFX_W - 96, 2, settings[sel].help, DIM);
		gfx_text(48, 380, "Left/Right: change   A: select   B: back without saving", DIM, 1);
		gfx_present();
	}
}

/* ---- Play ---- */

static void play(void)
{
	char err[160];
	if (!st.have_pplus_launcher) {
		say(BAD, "%s", "Project+'s launcher isn't on the card (apps/project+/ with boot.dol and boot.elf).");
		return;
	}
	frame(NULL);
	gfx_logo(GFX_W / 2, 150);
	gfx_text((GFX_W - gfx_text_width("Starting Project+", 2)) / 2, 300, "Starting Project+", TEXT, 2);
	gfx_present();
	gfx_present();
	if (chain_dol(st.pplus_launcher, st.pplus_argv0, "codespath=sd:/project+", err, sizeof(err)) != 0)
		say(BAD, "%s", err);
}

int main(int argc, char **argv)
{
	static const char *const items[] = {"Play", "Updates", "Settings", "Collect logs", "Exit"};
	int sel = 0;
#ifdef LAUNCHER_TESTSCRIPT
	ts_init();
#endif
	gfx_init();
	WPAD_Init();
	PAD_Init();
	SYS_Report("PEAKPLUS_LAUNCHER %s start\n", LAUNCHER_VERSION);
	sd_ok = sd_init() == 0;
	if (sd_ok) {
		sd_status(&st);
		if (st.updates_on && st.url[0])
			start(run_check);
	}
	SYS_Report("PEAKPLUS_LAUNCHER sd %d peak %s bo %s pplus %s launcher %s\n", sd_ok, st.peak_version, st.bo_version,
		   st.pplus_version, st.have_pplus_launcher ? st.pplus_launcher : "-");
	for (;;) {
		const int k = keys();
		if ((k & K_UP) && sel > 0) --sel;
		if ((k & K_DOWN) && sel < 4) ++sel;
		if (k & K_HOME)
			break;
		if (k & K_A) {
			message[0] = 0;
			if (sel == 0 && !working)
				play();
			else if (sel == 0)
				say(WARN, "%s", "Wait for the update check to finish.");
			else if (sel == 1)
				screen_updates();
			else if (sel == 2)
				screen_settings();
			else if (sel == 3) {
				char dir[48];
				const int n = sd_ok ? logs_collect(dir, sizeof(dir)) : -1;
				if (n > 0) {
					snprintf(message, sizeof(message), "Logs are in sd:/%s (%d file%s): send that folder.", dir, n, n == 1 ? "" : "s");
					message_color = ACCENT;
				} else
					say(BAD, "%s", "Couldn't collect the logs (is the SD card in and unlocked?).");
			} else
				break;
			if (sd_ok)
				sd_status(&st);
		}
		frame(NULL);
		{
			const int h = gfx_logo(GFX_W / 2, 18);
			const int top = 18 + (h ? h : 40) + 16;
			menu(items, 5, sel, 48, top, 220);
			status_panel(292, top, GFX_W - 292 - 48);
			if (inst.have_card && inst.card.news[0]) {
				gfx_text(292, top + 160, "News", ACCENT, 1);
				wrap(292, top + 180, GFX_W - 292 - 48, 4, inst.card.news, TEXT);
			}
		}
		gfx_present();
		{
			static int shown;
			if (!shown++)
				SYS_Report("PEAKPLUS_LAUNCHER home shown\n");
		}
	}
	if (working)
		say(WARN, "%s", "");
	while (working)
		usleep(50 * 1000); /* never leave in the middle of writing the card */
	SYS_Report("PEAKPLUS_LAUNCHER exit\n");
	return 0;
}
