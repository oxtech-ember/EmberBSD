/* Origin: EmberBSD sysinst text wizard, 2026-10-13. */
/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/param.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysctl.h>
#include <sys/disk.h>
#include <sys/dkio.h>
#include <sys/ioctl.h>
#include <curses.h>
#include <fcntl.h>
#include <pwd.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sha2.h>
#include "defs.h"
#include "msg_defs.h"
#include "menu_defs.h"
#include "wizard_ui.h"
#include "wizard.h"
#include "wizard_console.h"

bool wizard_active, wizard_automatic, wizard_installing;
bool wizard_custom;
bool wizard_initial_back, wizard_expert_requested;
static bool custom_palette;
static int stage;
static bool net_source;
static char source_url[STRSIZE];
static char hostname[64] = "emberbsd";
static char username[32] = "";
static char wizard_timezone[64] = "UTC";
static msg profile = MSG_w_profile_standard_no_x;
static int profile_index;
static bool profile_ready;
static int desktop_index;
static char desktop_bundle[STRSIZE], desktop_sum[129];
static char desktop_cache[STRSIZE];
static bool desktop_mounted;
#ifdef EMBER_BASE_RUNTIME_GCC16
static char runtime_bundle[STRSIZE], runtime_sum[129], runtime_cache[STRSIZE];
static bool runtime_mounted;
#endif
static const char *activity;
static char source_error[128];
static char boot_medium[STRSIZE];
static bool desktop_clear(void);
static void runtime_clear(void);

static bool
screen_ready(void)
{
	struct winsize size;
	if (ioctl(STDIN_FILENO, TIOCGWINSZ, &size) == 0 &&
	    size.ws_row > 0 && size.ws_col > 0 &&
	    (size.ws_row != getmaxy(stdscr) || size.ws_col != getmaxx(stdscr)))
	{
		if (resizeterm(size.ws_row, size.ws_col) == ERR)
			return false;
		if (mainwin != NULL)
			wresize(mainwin, size.ws_row - 2, size.ws_col - 2);
	}
	return getmaxy(stdscr) >= WIZARD_ROWS && getmaxx(stdscr) >= WIZARD_COLS;
}

static void
draw(const struct wizard_frame *f)
{
	static const short rgb_foreground[] = { 7, 2, 1, 3, 6, 4, 7, 5, 0 };
	static const short fallback_foreground[] = {
		COLOR_WHITE, COLOR_WHITE, COLOR_RED, COLOR_YELLOW, COLOR_YELLOW,
		COLOR_WHITE, COLOR_WHITE, COLOR_WHITE, COLOR_BLACK
	};
	int top, left;
	erase();
	/* Legacy helper windows and font changes can invalidate cached cells. */
	clearok(stdscr, TRUE);
	if (!screen_ready()) {
		addnstr(msg_string(MSG_w_resize),
		    getmaxx(stdscr) - 1);
		refresh();
		return;
	}
	wizard_frame_origin(getmaxy(stdscr), getmaxx(stdscr), &top, &left);
	if (has_colors()) {
		for (int p = 0; p <= WIZARD_SELECTED; p++)
			init_pair(3 + p, custom_palette ? rgb_foreground[p] : fallback_foreground[p],
			    p == WIZARD_SELECTED ? COLOR_YELLOW : COLOR_BLACK);
	}
	for (int y = 0; y < WIZARD_ROWS; y++) {
		for (int x = 0; x < WIZARD_COLS - 1; x++) {
			int p = f->color[y][x];
			attr_t attr = has_colors() ? COLOR_PAIR(3 + p) :
			    (p == WIZARD_SELECTED ? A_REVERSE : A_NORMAL);
			if (p == WIZARD_STRONG || (!custom_palette &&
			    (p == WIZARD_YELLOW || p == WIZARD_RED || p == WIZARD_AMBER)))
				attr |= A_BOLD;
			attrset(attr);
			mvaddnwstr(top + y, left + x, &f->text[y][x], 1);
		}
	}
	attrset(A_NORMAL);
	keypad(stdscr, TRUE);
	curs_set(0);
	touchwin(stdscr);
	refresh();
}

static void
frame(struct wizard_frame *f, const char *title)
{
	char label[64], step[64];

	snprintf(step, sizeof(step), fmtcheck(msg_string(MSG_w_step), "STEP %d OF 6"),
	    stage + 1);
	const struct wizard_labels labels = {
		.installation = msg_string(MSG_w_install_label),
		.step = step,
		.no_writes = msg_string(MSG_w_no_writes),
		.back = msg_string(MSG_w_back_button),
		.next = msg_string(MSG_w_continue_button),
		.navigation = msg_string(MSG_w_navigation),
		.steps = {
			msg_string(MSG_w_step_lang), msg_string(MSG_w_step_disk),
			msg_string(MSG_w_step_source), msg_string(MSG_w_step_system),
			msg_string(MSG_w_step_settings), msg_string(MSG_w_step_review)
		}
	};
	wizard_frame_init(f, stage, title, &labels);
	snprintf(label, sizeof(label), "EMBERBSD %s", EMBER_VERSION);
	wizard_frame_text(f, 0, 3, label, WIZARD_AMBER);
	if (wizard_installing) {
		wizard_frame_text(f, 2, 44, "                                 ", WIZARD_MUTED);
		wizard_frame_text(f, 2, 44, msg_string(MSG_w_writing), WIZARD_MUTED);
	}
}

enum choice_form {
	FORM_MENU, FORM_KEYBOARD, FORM_SOURCE, FORM_SYSTEM, FORM_DESKTOP,
	FORM_SETTINGS
};

static int
choose(const char *title, const char * const *options, int count, int first,
    enum choice_form form)
{
	struct wizard_frame f;
	int key, pos = first, focus = 0;
	bool settings_form = form == FORM_SETTINGS;
	bool source_form = form == FORM_SOURCE;
	bool system_form = form == FORM_SYSTEM;
	bool desktop_form = form == FORM_DESKTOP;

	for (;;) {
		int spacing = stage == 3 ? 3 : (stage == 4 ? 2 : 1);
		int visible = 1 + 9 / spacing;
		if (system_form) {
			spacing = 2;
			visible = 4;
		}
		if (stage == 1) {
			spacing = 2;
			visible = 2;
		}
		int start = pos >= visible ? pos - visible + 1 : 0;
		frame(&f, title);
		const char * const instructions[] = {
			msg_string(MSG_w_intro_hint),
			msg_string(MSG_w_disk_hint),
			msg_string(MSG_w_source_hint),
			msg_string(MSG_w_system_hint),
			msg_string(MSG_w_settings_hint),
			msg_string(MSG_w_review_hint)
		};
		if (stage >= 0 && stage < 6)
			wizard_frame_text(&f, 6, 22, form == FORM_KEYBOARD ?
			    msg_string(MSG_w_keyboard_hint) : instructions[stage],
			    WIZARD_MUTED);
		for (int i = start; i < count && i < start + visible; i++) {
			if (settings_form) {
				if (i < 4) {
					int color = i == pos ? WIZARD_SELECTED : WIZARD_TEXT;
					wizard_frame_text(&f, 9 + 2 * i, 22,
					    "                                                     ", color);
					wizard_frame_text(&f, 9 + 2 * i, 22, options[i], color);
				}
			} else if (source_form) {
				if (i < 2)
					wizard_frame_choice(&f, 9 + 4 * i, options[i], i == pos);
			} else if (system_form && i == 3)
				wizard_frame_text(&f, 17, 22, options[i],
				    i == pos ? WIZARD_SELECTED : WIZARD_AMBER);
			else
				wizard_frame_choice(&f, 9 + spacing * (i - start), options[i], i == pos);
			if (system_form && i < 3) {
				const char * const detail[] = {
					msg_string(MSG_w_base_no_x),
					msg_string(MSG_w_minimal_hint),
					msg_string(MSG_w_custom_hint)
				};
				wizard_frame_text(&f, 10 + 2 * i, 26, i == 0 && desktop_index == 1 ?
				    msg_string(MSG_w_base_with_x) : detail[i], WIZARD_MUTED);
			}
		}
		if (system_form)
			wizard_frame_text(&f, 19, 22, desktop_index == 2 ?
			    msg_string(MSG_w_plasma_ssh) : desktop_index ?
			    msg_string(MSG_w_xfce_ssh) :
			    msg_string(MSG_w_console_ssh), WIZARD_MUTED);
		if (desktop_form) {
			wizard_frame_text(&f, 6, 22,
			    msg_string(MSG_w_optional_desktop), WIZARD_MUTED);
			wizard_frame_text(&f, 10, 26, msg_string(MSG_w_console_hint), WIZARD_MUTED);
			wizard_frame_text(&f, 13, 26, msg_string(MSG_w_xfce_hint), WIZARD_MUTED);
			wizard_frame_text(&f, 16, 26, msg_string(MSG_w_plasma_hint), WIZARD_MUTED);
			wizard_frame_text(&f, 19, 22, msg_string(MSG_w_desktop_verify), WIZARD_MUTED);
		}
		if (settings_form)
			wizard_frame_text(&f, 17, 22,
			    msg_string(MSG_w_root_password), WIZARD_MUTED);
		if (source_form) {
			wizard_frame_text(&f, 10, 26, msg_string(MSG_w_source_offline), WIZARD_MUTED);
			wizard_frame_text(&f, 14, 26, msg_string(MSG_w_source_url_hint), WIZARD_MUTED);
			wizard_frame_text(&f, 17, 22, msg_string(MSG_w_custom_action),
			    pos == 2 ? WIZARD_SELECTED : WIZARD_AMBER);
			wizard_frame_text(&f, 18, 22, msg_string(MSG_w_log_action),
			    pos == 3 ? WIZARD_SELECTED : WIZARD_AMBER);
		}
		wizard_frame_text(&f, 21, 22, msg_string(MSG_w_back_button),
		    focus == 1 ? WIZARD_SELECTED : WIZARD_AMBER);
		wizard_frame_text(&f, 21, 58, msg_string(MSG_w_continue_button),
		    focus == 1 ? WIZARD_AMBER : WIZARD_SELECTED);
		if (source_error[0])
			wizard_frame_text(&f, 19, 22, source_error, WIZARD_RED);
		else if (stage == 1 && boot_medium[0]) {
			int media_row = count > 1 ? 14 : 12;
			wizard_frame_text(&f, media_row, 22, boot_medium, WIZARD_DISABLED);
			wizard_frame_text(&f, media_row + 1, 26,
			    msg_string(MSG_w_boot_media), WIZARD_MUTED);
		}
		if (stage == 1) {
			wizard_frame_text(&f, 10, 26, msg_string(MSG_w_target_disk), WIZARD_TEXT);
			wizard_frame_text(&f, 16, 22, msg_string(MSG_w_auto_layout), WIZARD_TEXT);
			wizard_frame_text(&f, 18, 22, msg_string(MSG_w_advanced_partition), WIZARD_AMBER);
			wizard_frame_text(&f, 19, 22, msg_string(MSG_w_erase_warning), WIZARD_YELLOW);
		}
		draw(&f);
		key = getch();
		if (key == 27 || key == KEY_LEFT)
			return -1;
		if (!screen_ready())
			continue;
		if (stage == 1 && (key == 'a' || key == 'A')) {
			wizard_expert_requested = true;
			return -1;
		}
		if (key == '\n' || key == '\r' || key == KEY_ENTER)
			return focus == 1 ? -1 :
			    (settings_form && focus == 2 ? 4 : pos);
		if (key == '\t') {
			focus = (focus + 1) % 3;
			continue;
		}
		if (key == KEY_UP)
			pos = wizard_menu_move(pos, source_form ? 4 : count, -1);
		if (key == KEY_DOWN)
			pos = wizard_menu_move(pos, source_form ? 4 : count, 1);
	}
}

static bool
input(const char *title, char *value, size_t size)
{
	struct wizard_frame f;
	char saved[STRSIZE];
	size_t len = strlen(value);
	int key, top, left;

	strlcpy(saved, value, sizeof(saved));
	for (;;) {
		frame(&f, title);
		wizard_frame_text(&f, 9, 22, value + (len > 52 ? len - 52 : 0),
		    WIZARD_SELECTED);
		wizard_frame_text(&f, 12, 22, msg_string(MSG_w_clear_field), WIZARD_MUTED);
		wizard_frame_text(&f, 19, 22, source_error, WIZARD_RED);
		draw(&f);
		curs_set(1);
		if (wizard_frame_origin(getmaxy(stdscr), getmaxx(stdscr), &top, &left))
			move(top + 9, left + 22 + (len < 52 ? (int)len : 52));
		refresh();
		key = getch();
		if (!screen_ready() && key != 27)
			continue;
		if (key == '\n' || key == '\r' || key == KEY_ENTER) {
			curs_set(0);
			return true;
		}
		if (key == 27) {
			strlcpy(value, saved, size);
			curs_set(0);
			return false;
		}
		if (key == 21)
			len = 0;
		else if (key == KEY_BACKSPACE || key == 127 || key == 8) {
			if (len > 0)
				len--;
		} else if (key >= ' ' && key <= '~' && len + 1 < size)
			value[len++] = key;
		value[len] = '\0';
	}
}

int
wizard_intro(void)
{
	struct wizard_frame f;
	char label[64];
	int key;

#ifndef MACH_amd64
	return 0;
#endif
	custom_palette = wizard_console_setup();
	if (!screen_ready())
		return 0;
	for (;;) {
		wizard_frame_clear(&f);
		wizard_frame_logo(&f);
		wizard_frame_text(&f, 0, 3, "EMBERBSD " EMBER_VERSION,
		    WIZARD_AMBER);
		wizard_frame_text(&f, 0, 62, msg_string(MSG_w_install_label), WIZARD_MUTED);
		for (int x = 3; x < 77; x++) {
			wizard_frame_text(&f, 1, x, "-", WIZARD_EDGE);
			wizard_frame_text(&f, 22, x, "-", WIZARD_EDGE);
		}
		wizard_frame_text(&f, 2, 3, msg_string(MSG_w_welcome), WIZARD_STRONG);
		wizard_frame_text(&f, 18, 4,
		    msg_string(MSG_w_welcome_hint), WIZARD_MUTED);
		wizard_frame_text(&f, 20, 3, msg_string(MSG_w_start_button), WIZARD_SELECTED);
		wizard_frame_text(&f, 20, 40, msg_string(MSG_w_advanced_button), WIZARD_AMBER);
		wizard_frame_text(&f, 23, 3, msg_string(MSG_w_welcome_keys), WIZARD_MUTED);
		snprintf(label, sizeof(label), fmtcheck(msg_string(MSG_w_build), "Build: %s"), EMBER_BUILD_ID);
		wizard_frame_text(&f, 24, 3, label, WIZARD_MUTED);
		draw(&f);
		key = getch();
		if (key == '\n' || key == '\r' || key == KEY_ENTER)
			return 1;
		if (key == 'a' || key == 'A' || key == 27)
			return 0;
		if (key == 'q' || key == 'Q')
			return -1;
	}
}

int
wizard_initial_choice(const char *title, const char * const *names, int count,
    int first, bool keyboard)
{
	stage = 0;
	int rv = choose(title, names, count, first,
	    keyboard ? FORM_KEYBOARD : FORM_MENU);
	wizard_initial_back = rv < 0;
	return rv;
}

void
wizard_release_console(void)
{
	desktop_clear();
	runtime_clear();
	wizard_console_restore();
	custom_palette = false;
	screen_ready();
	clear();
	refresh();
}

int
wizard_disk_choice(const char * const *names, int count)
{
	return choose(msg_string(MSG_w_disk_title), names, count, 0, FORM_MENU);
}

void
wizard_record_boot_medium(const char *description)
{
	strlcpy(boot_medium, description, sizeof(boot_medium));
}

bool
wizard_disk_is_root(const char *dev)
{
	int mib[2] = { CTL_KERN, KERN_ROOT_DEVICE };
	char rootdev[SSTRSIZE], node[STRSIZE];
	size_t size = sizeof(rootdev);
	struct dkwedge_info wedge;
	int fd, rv;

	if (sysctl(mib, 2, rootdev, &size, NULL, 0) != 0)
		return true;
	rootdev[sizeof(rootdev) - 1] = '\0';
	if (strncmp(rootdev, "dk", 2) != 0)
		return strcmp(rootdev, dev) == 0;
	if (strcmp(rootdev, dev) == 0)
		return true;
	snprintf(node, sizeof(node), "/dev/r%s", rootdev);
	fd = open(node, O_RDONLY);
	if (fd < 0)
		return true;
	rv = ioctl(fd, DIOCGWEDGEINFO, &wedge);
	close(fd);
	if (rv != 0)
		return true;
	wedge.dkw_parent[sizeof(wedge.dkw_parent) - 1] = '\0';
	return strcmp(wedge.dkw_parent, dev) == 0;
}

static int
select_source(void)
{
	const char * const options[] = {
		msg_string(MSG_w_usb_option), msg_string(MSG_w_net_option),
		msg_string(MSG_w_custom_option), msg_string(MSG_w_log_option), msg_string(MSG_w_back)
	};
	int choice = choose(msg_string(MSG_w_source_title), options, 5,
	    net_source ? 1 : 0, FORM_SOURCE);
	if (choice < 0 || choice == 4)
		return SET_ABANDON;
	if (choice == 3) {
		char lines[9][STRSIZE], line[STRSIZE];
		const char *entries[10];
		int count = 0;
		FILE *fp = fopen("/tmp/sysinst.log", "r");
		if (fp != NULL) {
			while (fgets(line, sizeof(line), fp) != NULL) {
				line[strcspn(line, "\r\n")] = '\0';
				if (count == 9) {
					memmove(lines, lines + 1, sizeof(lines[0]) * 8);
					count--;
				}
				strlcpy(lines[count++], line, sizeof(lines[0]));
			}
			fclose(fp);
		}
		for (int n = 0; n < count; n++)
			entries[n] = lines[n];
		entries[count++] = msg_string(MSG_w_source_return);
		choose(msg_string(MSG_w_log_title), entries, count, count - 1, FORM_MENU);
		return SET_RETRY;
	}
	source_error[0] = '\0';
	net_source = choice != 0;
	fetch_fn = NULL;
	if (!net_source) {
		strlcpy(set_dir_bin, "/" ARCH_SUBDIR "/binary/sets", sizeof(set_dir_bin));
		strlcpy(set_dir_src, "/source/sets", sizeof(set_dir_src));
		return get_via_cdrom();
	}
	if (source_url[0] == '\0') {
		const char *prefix = SYSINST_FTP_SET_DIR_BIN;
		while (*prefix == '/')
			prefix++;
		snprintf(source_url, sizeof(source_url),
		    "https://%s/%s%s%s", SYSINST_HTTP_HOST,
		    SYSINST_FTP_DIR, *prefix ? "/" : "", prefix);
	}
	if (!input(msg_string(MSG_w_url_title), source_url,
	    sizeof(source_url)))
		return SET_RETRY;
	int rv = wizard_network_source(source_url);
	if (rv != SET_OK)
		strlcpy(source_error, msg_string(MSG_w_network_error),
		    sizeof(source_error));
	return rv;
}

static bool
bundle_clear(char *bundle, char *sum, char *cache, bool *mounted)
{
	if (bundle[0])
		unlink(bundle);
	bundle[0] = '\0';
	sum[0] = '\0';
	if (*mounted) {
		if (run_program(RUN_SILENT | RUN_ERROR_OK,
		    "/sbin/umount %s", cache) != 0)
			return false;
		*mounted = false;
	}
	if (cache[0])
		rmdir(cache);
	cache[0] = '\0';
	return true;
}

/* Freeze and verify package bytes before any disk writes. */
static bool
bundle_preflight(const char *manifest, const char *bundle_name, size_t limit,
    char *bundle, char *sum, char *cache, bool *mounted)
{
	char expected[129], actual[129], path[STRSIZE];
	unsigned char buffer[16384];
	struct stat st;
	struct statvfs fs;
	FILE *fp, *input = NULL, *output = NULL;
	size_t n, total = 0;
	bool ok = false;
	int fd;

	if (!bundle_clear(bundle, sum, cache, mounted))
		return false;
	fp = fopen(manifest, "r");
	if (fp == NULL)
		return false;
	int match = wizard_checksum_entry(fp, bundle_name, expected);
	fclose(fp);
	if (match != 1)
		return false;
	strlcpy(cache, "/tmp/ember-package-cache.XXXXXX", STRSIZE);
	if (mkdtemp(cache) == NULL) {
		cache[0] = '\0';
		return false;
	}
	/* ISO miniroots are small. Network staging also needs a hard size cap. */
	if (net_source || statvfs("/tmp", &fs) != 0 || fs.f_frsize == 0 ||
	    fs.f_bavail < limit / fs.f_frsize) {
		if (run_program(RUN_SILENT | RUN_ERROR_OK,
		    "/sbin/mount_tmpfs -s %zu -o nosuid,nodev tmpfs %s",
		    limit, cache) != 0)
			goto out;
		*mounted = true;
	}
	snprintf(bundle, STRSIZE, "%s/bundle.XXXXXX", cache);
	fd = mkstemp(bundle);
	if (fd < 0) {
		bundle[0] = '\0';
		goto out;
	}
	close(fd);
	if (net_source) {
		if (run_program(RUN_SILENT | RUN_ERROR_OK,
		    "/usr/bin/ftp -q 30 -o %s %s/%s",
		    bundle, source_url, bundle_name) != 0)
			goto out;
	} else {
		snprintf(path, sizeof(path), "%s/%s", ext_dir_bin, bundle_name);
		fd = open(path, O_RDONLY | O_NONBLOCK);
		if (fd < 0)
			goto out;
		if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
		    st.st_size < 1 || st.st_size > (off_t)(limit)) {
			close(fd);
			goto out;
		}
		input = fdopen(fd, "rb");
		if (input == NULL) {
			close(fd);
			goto out;
		}
		output = fopen(bundle, "wb");
		if (output == NULL)
			goto out;
		for (;;) {
			n = fread(buffer, 1, sizeof(buffer), input);
			if ((ferror)(input))
				goto out;
			if (n == 0)
				break;
			total += n;
			if (total > limit || fwrite(buffer, 1, n, output) != n)
				goto out;
			if ((feof)(input))
				break;
		}
		int error = fclose(output);
		output = NULL;
		if (error != 0)
			goto out;
	}
	ok = stat(bundle, &st) == 0 && S_ISREG(st.st_mode) &&
	    st.st_size > 0 && st.st_size <= (off_t)(limit) &&
	    SHA512_File(bundle, actual) != NULL &&
	    strcmp(expected, actual) == 0;
out:
	if (input != NULL)
		fclose(input);
	if (output != NULL)
		fclose(output);
	if (ok)
		strlcpy(sum, expected, 129);
	else
		bundle_clear(bundle, sum, cache, mounted);
	return ok;
}

static bool
desktop_clear(void)
{
	return bundle_clear(desktop_bundle, desktop_sum, desktop_cache, &desktop_mounted);
}

static bool
desktop_preflight(const char *manifest)
{
	if (desktop_index == 0)
		return desktop_clear();
	if (desktop_index != 1 && desktop_index != 2)
		return false;
	return bundle_preflight(manifest, desktop_index == 2 ?
	    "desktop-plasma.tar.xz" : "desktop-xfce.tar.xz", 512 * MEG,
	    desktop_bundle, desktop_sum, desktop_cache, &desktop_mounted);
}

static void
runtime_clear(void)
{
#ifdef EMBER_BASE_RUNTIME_GCC16
	(void)bundle_clear(runtime_bundle, runtime_sum, runtime_cache, &runtime_mounted);
#endif
}

static bool
runtime_preflight(const char *manifest)
{
#ifdef EMBER_BASE_RUNTIME_GCC16
	return bundle_preflight(manifest, "runtime-gcc16.tar.xz", 64 * MEG,
	    runtime_bundle, runtime_sum, runtime_cache, &runtime_mounted);
#else
	(void)manifest;
	return true;
#endif
}

/* This image requires the guided preflight before any destructive action. */
bool
wizard_allow_install(bool guided)
{
#ifdef EMBER_BASE_RUNTIME_GCC16
	if (!guided) {
		hit_enter_to_continue(msg_string(MSG_w_guided_required), NULL);
		return false;
	}
#else
	(void)guided;
#endif
	return true;
}

bool
wizard_apply_runtime(void)
{
#ifdef EMBER_BASE_RUNTIME_GCC16
	char sum[129], archive[MAXPATHLEN], cache[MAXPATHLEN];
	const char *root;

	if (!wizard_active || runtime_bundle[0] == '\0')
		return false;
	/* Bootstrap with live tools before executing a target child process. */
	(void)unsetenv("LD_LIBRARY_PATH");
	(void)unsetenv("LD_PRELOAD");
	wizard_progress(msg_string(MSG_w_runtime_progress));
	make_target_dir("/var/cache/ember-runtime");
	strlcpy(archive, target_expand("/var/cache/ember-runtime.tar.xz"),
	    sizeof(archive));
	strlcpy(cache, target_expand("/var/cache/ember-runtime"), sizeof(cache));
	root = target_prefix();
	/* make_argv supports single quotes, without escape sequences. */
	if (strchr(archive, '\'') != NULL || strchr(cache, '\'') != NULL ||
	    strchr(root, '\'') != NULL)
		return false;
	if (cp_to_target(runtime_bundle, "/var/cache/ember-runtime.tar.xz") != 0 ||
	    SHA512_File(archive, sum) == NULL ||
	    strcmp(sum, runtime_sum) != 0 ||
	    run_program(RUN_PROGRESS,
	    "/usr/bin/tar -xpf '%s' -C '%s'", archive, cache) != 0 ||
	    run_program(RUN_PROGRESS, root[0] != '\0' ?
	    "/usr/libexec/ember-runtime-install --root '%s'" :
	    "/usr/libexec/ember-runtime-install", root) != 0 ||
	    run_program(RUN_PROGRESS | RUN_CHROOT,
	    "/usr/sbin/pkg_info -K /usr/pkg/pkgdb -qe gcc16-runtime-16.2.0nb1") != 0)
		return false;
	unlink(target_expand("/var/cache/ember-runtime.tar.xz"));
	runtime_clear();
#endif
	return true;
}

static bool
preflight(void)
{
	char idpath[STRSIZE], sums[STRSIZE], id[128];
	char *newline;
	FILE *fp;
	struct stat st;
	bool ok = false;
	int fd;

	wizard_progress(msg_string(MSG_w_source_progress));
	if (net_source) {
		strlcpy(idpath, "/tmp/ember-build-id.XXXXXX", sizeof(idpath));
		strlcpy(sums, "/tmp/ember-checksums.XXXXXX", sizeof(sums));
		fd = mkstemp(idpath);
		if (fd < 0)
			return false;
		close(fd);
		fd = mkstemp(sums);
		if (fd < 0) {
			unlink(idpath);
			return false;
		}
		close(fd);
		if (run_program(RUN_SILENT | RUN_ERROR_OK,
		    "/usr/bin/ftp -q 20 -o %s %s/BUILDID", idpath, source_url) != 0 ||
		    run_program(RUN_SILENT | RUN_ERROR_OK,
		    "/usr/bin/ftp -q 20 -o %s %s/SHA512", sums, source_url) != 0)
			goto out;
	} else {
		snprintf(idpath, sizeof(idpath), "%s/BUILDID", ext_dir_bin);
		snprintf(sums, sizeof(sums), "%s/SHA512", ext_dir_bin);
	}
	fp = fopen(idpath, "r");
	if (fp == NULL)
		goto out;
	if (fgets(id, sizeof(id), fp) == NULL) {
		fclose(fp);
		goto out;
	}
	fclose(fp);
	newline = strchr(id, '\n');
	if (newline)
		*newline = '\0';
	if (strcmp(id, EMBER_BUILD_ID) != 0 ||
	    stat(sums, &st) != 0 || st.st_size > 1024 * 1024)
		goto out;
	ok = wizard_check_sets(sums) == SET_OK;
	if (ok)
		ok = runtime_preflight(sums);
	if (ok)
		ok = desktop_preflight(sums);
out:
	if (net_source) {
		unlink(idpath);
		unlink(sums);
	}
	if (!ok)
		strlcpy(source_error, msg_string(MSG_w_source_error),
		    sizeof(source_error));
	return ok;
}

int
wizard_retry_source(void)
{
	int oldstage = stage;
	stage = 2;
	for (;;) {
		int rv = select_source();
		if (rv == SET_ABANDON) {
			stage = oldstage;
			return rv;
		}
		if (rv == SET_OK && preflight()) {
			stage = oldstage;
			return SET_OK;
		}
	}
}

static bool
settings(void)
{
	const char * const zones[] = {
		"UTC", "Europe/Moscow", "Europe/Berlin", "America/New_York",
		"Asia/Tokyo", msg_string(MSG_w_back)
	};
	char hostline[80], userline[80], tzline[80], netline[80];
	const char *options[5] = { hostline, tzline, netline, userline,
	    msg_string(MSG_w_continue_review) };
	for (;;) {
		snprintf(hostline, sizeof(hostline), fmtcheck(msg_string(MSG_w_computer_label), "Computer name    %s"), hostname);
		snprintf(tzline, sizeof(tzline), fmtcheck(msg_string(MSG_w_timezone_label), "Time zone        %s"), wizard_timezone);
		snprintf(netline, sizeof(netline), fmtcheck(msg_string(MSG_w_network_label), "Network          %s"),
		    network_up ? msg_string(MSG_w_network_configured) : msg_string(MSG_w_network_optional));
		snprintf(userline, sizeof(userline), fmtcheck(msg_string(MSG_w_account_label), "Local account    %s"),
		    username[0] ? username : msg_string(MSG_w_account_empty));
		int choice = choose(msg_string(MSG_w_settings_title), options, 5, 4, FORM_SETTINGS);
		if (choice < 0)
			return false;
		if (choice == 4)
			return true;
		if (choice == 0) {
			char val[sizeof(hostname)];
			strlcpy(val, hostname, sizeof(val));
			while (input(msg_string(MSG_w_hostname_title), val,
			    sizeof(val))) {
				if (wizard_valid_name(val, 0)) {
					strlcpy(hostname, val, sizeof(hostname));
					break;
				}
				strlcpy(source_error, msg_string(MSG_w_hostname_error), sizeof(source_error));
			}
			source_error[0] = '\0';
		} else if (choice == 1) {
			int z = choose(msg_string(MSG_w_timezone_title), zones, 6, 0, FORM_MENU);
			if (z >= 0 && z < 5)
				strlcpy(wizard_timezone, zones[z], sizeof(wizard_timezone));
		} else if (choice == 3) {
			char val[sizeof(username)];
			strlcpy(val, username, sizeof(val));
			while (input(msg_string(MSG_w_username_title), val,
			    sizeof(val))) {
				if (val[0] == '\0' || (wizard_valid_name(val, 1) &&
				    getpwnam(val) == NULL)) {
					strlcpy(username, val, sizeof(username));
					break;
				}
				strlcpy(source_error, msg_string(MSG_w_username_error),
				    sizeof(source_error));
			}
			source_error[0] = '\0';
		} else {
			network_up = 0;
			config_network(0);
		}
	}
}

static bool
layout(struct install_partition_desc *install)
{
	wizard_automatic = true;
	if (wizard_automatic) {
#if defined(HAVE_GPT) && defined(MACH_amd64)
		extern const struct disk_partitioning_scheme gpt_parts;
		struct disk_partitions *parts = gpt_parts.create_new_for_disk(
		    pm->diskdev, 0, pm->dlsize, true, NULL);
		if (parts == NULL)
			return false;
		if (pm->parts != NULL)
			pm->parts->pscheme->free(pm->parts);
		pm->parts = parts;
		pm->ptstart = 0;
		pm->ptsize = pm->dlsize;
#else
		return false;
#endif
	}
	return md_get_info(install) && md_make_bsd_partitions(install) == 1;
}

static int
review(const struct install_partition_desc *install)
{
	struct wizard_frame f;
	char text[128];
	int key;

	frame(&f, msg_string(MSG_w_review_title));
	wizard_frame_text(&f, 6, 22, msg_string(MSG_w_review_hint), WIZARD_MUTED);
	snprintf(text, sizeof(text), fmtcheck(msg_string(MSG_w_review_target), "Target       %s"), pm->diskdev_descr);
	wizard_frame_text(&f, 9, 22, text, WIZARD_TEXT);
	snprintf(text, sizeof(text), fmtcheck(msg_string(MSG_w_review_layout), "Layout       %s"), msg_string(pm->parts->pscheme->short_name));
	for (size_t i = 0; i < install->num; i++) {
		const struct part_usage_info *p = &install->infos[i];
		char part[64];
		if (p->size == 0)
			continue;
		if (p->size < 0)
			snprintf(part, sizeof(part), " / %s %" PRIu64 "%% RAM",
			    p->mount, (uint64_t)(-p->size));
		else
			snprintf(part, sizeof(part), " / %s %" PRIu64 " MiB",
			    p->type == PT_EFI_SYSTEM ? "EFI" : (p->mount[0] ?
			    p->mount : getfslabelname(p->fs_type, p->fs_version)),
			    (uint64_t)p->size * pm->sectorsize / MEG);
		strlcat(text, part, sizeof(text));
	}
	/* Keep the partition plan visible within the 53-column content area. */
	if (strlen(text) > 53) {
		size_t split = 13;
		for (size_t i = 13; i <= 53; i++) {
			if (strncmp(text + i, " / ", 3) == 0)
				split = i;
		}
		char next[sizeof(text)];
		strlcpy(next, text + split + 3, sizeof(next));
		text[split] = '\0';
		wizard_frame_text(&f, 12, 22, next, WIZARD_MUTED);
	}
	wizard_frame_text(&f, 11, 22, text, WIZARD_TEXT);
	if (wizard_optional_omissions()) {
		snprintf(text, sizeof(text), fmtcheck(msg_string(MSG_w_review_omitted), "Optional compatibility sets omitted: %u"),
		    wizard_optional_omissions());
		wizard_frame_text(&f, 20, 22, text, WIZARD_MUTED);
	}
	if (net_source) {
		char host[STRSIZE], path[STRSIZE];
		int secure;
		if (wizard_parse_url(source_url, host, sizeof(host), path,
		    sizeof(path), &secure)) {
			snprintf(text, sizeof(text), fmtcheck(msg_string(MSG_w_review_source_net), "Source       %s / %s"), secure ? "HTTPS" : "HTTP", host);
			wizard_frame_text(&f, 13, 22, text, WIZARD_TEXT);
		}
	} else
		wizard_frame_text(&f, 13, 22, msg_string(MSG_w_review_source_usb), WIZARD_TEXT);
	snprintf(text, sizeof(text), fmtcheck(msg_string(MSG_w_review_build), "Build        %s"), EMBER_BUILD_ID);
	wizard_frame_text(&f, 14, 22, text, WIZARD_MUTED);
	snprintf(text, sizeof(text), fmtcheck(msg_string(MSG_w_review_system), "System       %s"), msg_string(profile));
	wizard_frame_text(&f, 15, 22, text, WIZARD_TEXT);
	wizard_frame_text(&f, 16, 22, desktop_index == 2 ?
	    msg_string(MSG_w_review_plasma) : desktop_index ?
	    msg_string(MSG_w_review_xfce) :
	    msg_string(MSG_w_review_console), WIZARD_TEXT);
	snprintf(text, sizeof(text), fmtcheck(msg_string(MSG_w_review_computer), "Computer     %s"), hostname);
	wizard_frame_text(&f, 17, 22, text, WIZARD_TEXT);
	snprintf(text, sizeof(text), fmtcheck(msg_string(MSG_w_review_user), "%s / user: %s"), wizard_timezone,
	    username[0] ? username : msg_string(MSG_w_none_lower));
	wizard_frame_text(&f, 18, 22, text, WIZARD_MUTED);
	wizard_frame_text(&f, 19, 22,
	    msg_string(MSG_w_erase_caps), WIZARD_YELLOW);
	wizard_frame_text(&f, 21, 56, "                       ", WIZARD_TEXT);
	wizard_frame_text(&f, 21, 56, msg_string(MSG_w_install_action), WIZARD_SELECTED);
	wizard_frame_text(&f, 23, 3,
	    msg_string(MSG_w_review_keys), WIZARD_MUTED);
	for (;;) {
		bool ready = screen_ready();
		draw(&f);
		key = getch();
		if (ready && screen_ready() &&
		    wizard_can_confirm(key, getmaxy(stdscr), getmaxx(stdscr)))
			return 1;
		if (key == 27 || key == KEY_LEFT)
			return 0;
	}
}

bool
wizard_prepare(struct install_partition_desc *install)
{
	const char * const desktops[] = {
		msg_string(MSG_w_console_option), msg_string(MSG_w_xfce_option),
		msg_string(MSG_w_plasma_option)
	};
	stage = 1;
	wizard_expert_requested = false;
	boot_medium[0] = '\0';
	profile_ready = false;
	wizard_installing = false;
	for (;;) {
		if (stage == 1) {
			free_install_desc(install);
			memset(install, 0, sizeof(*install));
			partman_go = 0;
			if (find_disks("install", false) < 0)
				return false;
			if (!layout(install))
				continue;
			stage = 2;
		} else if (stage == 2) {
			int rv = select_source();
			if (rv == SET_ABANDON)
				stage = 1;
			else if (rv == SET_OK)
				stage = 3;
		} else if (stage == 3) {
			char graphics[64];
			snprintf(graphics, sizeof(graphics), fmtcheck(msg_string(MSG_w_graphics_button), "[ Graphics: %s ]"),
			    desktop_index == 2 ? "KDE Plasma" :
			    (desktop_index ? "XFCE + Wi-Fi" : msg_string(MSG_w_none_upper)));
			const char *profiles[] = {
				msg_string(MSG_w_standard_option), msg_string(MSG_w_minimal_option), msg_string(MSG_w_custom_components), graphics
			};
			int p = choose(msg_string(MSG_w_system_title), profiles, 4, profile_index, FORM_SYSTEM);
			if (p == 3) {
				int d = choose(msg_string(MSG_w_graphics_title), desktops, 3, desktop_index, FORM_DESKTOP);
				if (d >= 0 && d < 3)
					desktop_index = d;
				continue;
			}
			if (p < 0) {
				stage = 2;
				continue;
			}
			if (!profile_ready || p != profile_index)
				init_set_status(p == 0 ? SFLAG_NOX : SFLAG_MINIMAL);
			profile_index = p;
			profile_ready = true;
			wizard_custom = p == 2;
			wizard_limit_sets();
			if (p == 2)
				customise_sets();
			wizard_desktop_sets(desktop_index == 1);
			profile = p == 0 ? (desktop_index == 1 ? MSG_w_profile_standard :
			    MSG_w_profile_standard_no_x) :
			    (p == 1 ? MSG_w_profile_minimal : MSG_w_profile_custom);
			stage = 4;
		} else if (stage == 4) {
			stage = settings() ? 5 : 3;
		} else {
			if (!preflight()) {
				stage = 2;
				continue;
			}
			if (review(install))
				return true;
			stage = 4;
		}
	}
}

void
wizard_progress(const char *what)
{
	struct wizard_frame f;
	activity = what;
	frame(&f, wizard_installing ? msg_string(MSG_w_progress_installing) : msg_string(MSG_w_progress_checking));
	wizard_frame_text(&f, 6, 22, what, WIZARD_AMBER);
	wizard_frame_text(&f, 19, 22, msg_string(MSG_w_progress_log), WIZARD_MUTED);
	wizard_frame_text(&f, 21, 22, msg_string(MSG_w_progress_keep), WIZARD_TEXT);
	draw(&f);
}

WINDOW *
wizard_command_window(void)
{
	WINDOW *win;
	int top, left;
	wizard_progress(activity != NULL ? activity : msg_string(MSG_w_progress_preparing));
	if (!wizard_frame_origin(getmaxy(stdscr), getmaxx(stdscr), &top, &left))
		return NULL;
	win = subwin(stdscr, 10, 53, top + 9, left + 22);
	if (win != NULL) {
		scrollok(win, TRUE);
		wbkgd(win, has_colors() ? COLOR_PAIR(3) : A_NORMAL);
	}
	return win;
}

/* Use the normal account skeleton, with a locale for this new login only. */
static bool
wizard_add_user(void)
{
	const char *locale = msg_string(MSG_sysinst_message_locale);
	char target_skel[PATH_MAX], skel[sizeof("/tmp/sysinst-skel.XXXXXX")] =
	    "/tmp/sysinst-skel.XXXXXX";
	char profile_path[sizeof(skel) + sizeof("/.profile")];
	int fd, error = -1;

	if (desktop_index == 0 || locale == NULL ||
	    strncmp(locale, "ru_RU.", 6) != 0)
		return run_program(RUN_PROGRESS | RUN_CHROOT,
		    "/usr/sbin/useradd -m -s /bin/sh -G wheel %s", username) == 0;

	if (strlcpy(target_skel, target_expand(skel), sizeof(target_skel)) >=
	    sizeof(target_skel) || mkdtemp(target_skel) == NULL)
		return false;
	snprintf(skel, sizeof(skel), "/tmp/%s", strrchr(target_skel, '/') + 1);
	if (run_program(RUN_PROGRESS | RUN_CHROOT, "/bin/cp -R /etc/skel/. %s",
	    skel) == 0) {
		snprintf(profile_path, sizeof(profile_path), "%s/.profile", skel);
		fd = open(target_expand(profile_path),
		    O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW, 0644);
		if (fd != -1) {
			int written = dprintf(fd, "\n# Language for this login.\n"
			    "export LANG=ru_RU.UTF-8\nexport LANGUAGE=ru\n");
			if (close(fd) == 0 && written >= 0)
				error = run_program(RUN_PROGRESS | RUN_CHROOT,
				    "/usr/sbin/useradd -m -s /bin/sh -G wheel -k %s %s",
				    skel, username);
		}
	}
	if (run_program(RUN_PROGRESS | RUN_CHROOT, "/bin/rm -rf %s", skel) != 0)
		return false;
	return error == 0;
}

bool
wizard_configure(void)
{
	char path[STRSIZE], zone[STRSIZE];
	const char * const done[] = { msg_string(MSG_w_finish), msg_string(MSG_w_advanced_settings) };

	wizard_progress(msg_string(MSG_w_apply_settings));
	if (network_up)
		mnt_net_config();
	if (desktop_index != 0) {
		char sum[129];
		make_target_dir("/var/cache/ember-desktop");
		if (desktop_bundle[0] == '\0' ||
		    cp_to_target(desktop_bundle, "/var/cache/ember-desktop.tar.xz") != 0 ||
		    SHA512_File(target_expand("/var/cache/ember-desktop.tar.xz"), sum) == NULL ||
		    strcmp(sum, desktop_sum) != 0 ||
		    run_program(RUN_PROGRESS | RUN_CHROOT,
		    "/usr/bin/tar -xpf /var/cache/ember-desktop.tar.xz -C /var/cache/ember-desktop") != 0 ||
		    run_program(RUN_PROGRESS | RUN_CHROOT,
		    "/usr/libexec/ember-desktop-install %s",
		    desktop_index == 2 ? "plasma" : "xfce") != 0)
			return false;
		unlink(target_expand("/var/cache/ember-desktop.tar.xz"));
		desktop_clear();
	}
	if (del_rc_conf("hostname") != 0)
		return false;
	add_rc_conf("hostname=%s\n", hostname);
	strlcpy(zone, target_expand("/usr/share/zoneinfo/"), sizeof(zone));
	strlcat(zone, wizard_timezone, sizeof(zone));
	if (!file_exists_p(zone))
		return false;
	strlcpy(path, target_expand("/etc/localtime"), sizeof(path));
	snprintf(zone, sizeof(zone), "/usr/share/zoneinfo/%s", wizard_timezone);
	if ((unlink(path) != 0 && errno != ENOENT) || symlink(zone, path) != 0)
		return false;
	if (username[0]) {
		if (!wizard_add_user() ||
		    run_program(RUN_DISPLAY | RUN_PROGRESS | RUN_CHROOT,
		    "passwd -l %s", username) != 0)
			return false;
	}
	for (;;) {
		int choice = choose(msg_string(MSG_w_finished_title), done, 2, 0, FORM_MENU);
		if (choice == 0)
			return true;
		if (choice == 1)
			do_configmenu(NULL);
	}
}
