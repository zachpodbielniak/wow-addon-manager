/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* test-format.c - GTest suite for the output formatter */

/* These run with stdout redirected to a file, so wowam_format_init() sees a
 * pipe rather than a terminal.  That is the mode the tests care about: it is
 * what the integration suite captures and what a script consuming wowam
 * sees, so it must stay tab separated, unindented, uncoloured and - above
 * all - lossless.  The terminal path is exercised by eye; what can be pinned
 * here is that piping never mangles a value. */

#include "wowam.h"

#include <glib/gstdio.h>

#include <string.h>

/* Runs @body with stdout captured, and returns what it printed. */
static gchar *
capture(
    void          (*body)(gpointer),
    gpointer        data
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autofree gchar *contents = NULL;
	gint captured;
	gint saved;
	gint fd;

	fd = g_file_open_tmp("wowam-capture-XXXXXX", &path, &error);
	g_assert_no_error(error);
	g_assert_cmpint(fd, >=, 0);

	(void)fflush(stdout);
	saved = dup(STDOUT_FILENO);
	g_assert_cmpint(saved, >=, 0);
	g_assert_cmpint(dup2(fd, STDOUT_FILENO), >=, 0);

	body(data);

	(void)fflush(stdout);
	captured = dup2(saved, STDOUT_FILENO);
	g_assert_cmpint(captured, >=, 0);
	(void)close(saved);
	(void)close(fd);

	g_file_get_contents(path, &contents, NULL, &error);
	g_assert_no_error(error);
	g_assert_cmpint(g_unlink(path), ==, 0);

	/* Under --tap, GLib prefixes every stdout line with "# " so that output
	 * which is not TAP reads as a comment.  Strip that back off: it is
	 * harness framing, not the output under test. */
	{
		g_auto(GStrv) lines = NULL;
		g_autoptr(GString) clean = NULL;
		gsize i;

		lines = g_strsplit(contents, "\n", -1);
		clean = g_string_new(NULL);

		for (i = 0; NULL != lines[i]; i++) {
			const gchar *line = lines[i];

			/* The final element after a trailing newline is empty and must
			 * not become a line of its own. */
			if ('\0' == line[0] && NULL == lines[i + 1]) {
				break;
			}

			if (g_str_has_prefix(line, "# ")) {
				line += 2;
			}

			g_string_append(clean, line);
			g_string_append_c(clean, '\n');
		}

		g_free(contents);
		contents = g_strdup(clean->str);
	}

	return g_steal_pointer(&contents);
}

/* Piped output is not a terminal, which is what every assertion below
 * depends on. */
static void
test_not_a_terminal_when_piped(void)
{
	g_assert_false(wowam_format_is_terminal());
	g_assert_cmpint(wowam_format_width(), ==, 0);
}

/* Colour would corrupt a value for anything parsing the output. */
static void
test_no_colour_when_piped(void)
{
	g_autofree gchar *styled = NULL;

	styled = wowam_style(WOWAM_STYLE_BAD, "Deadly Boss Mods (DBM)");
	g_assert_cmpstr(styled, ==, "Deadly Boss Mods (DBM)");
	g_assert_null(strchr(styled, '\033'));
}

static void
print_table(
    gpointer    data
){
	WowamTable *table = data;

	wowam_table_print(table);
}

/* A piped table is tab separated with no indent, so cut(1) works on it. */
static void
test_table_is_tab_separated(void)
{
	g_autoptr(WowamTable) table = NULL;
	g_autofree gchar *output = NULL;
	g_auto(GStrv) lines = NULL;
	g_auto(GStrv) cells = NULL;

	table = wowam_table_new();
	wowam_table_column(table, "ID", WOWAM_ALIGN_RIGHT, WOWAM_STYLE_ID, FALSE);
	wowam_table_column(table, "SLUG", WOWAM_ALIGN_LEFT, WOWAM_STYLE_PLAIN, FALSE);
	wowam_table_row(table, "3358", "deadly-boss-mods", NULL);

	output = capture(print_table, table);
	lines = g_strsplit(output, "\n", -1);

	g_assert_cmpstr(lines[0], ==, "ID\tSLUG");
	g_assert_cmpstr(lines[1], ==, "3358\tdeadly-boss-mods");

	cells = g_strsplit(lines[1], "\t", -1);
	g_assert_cmpstr(cells[0], ==, "3358");
	g_assert_cmpstr(cells[1], ==, "deadly-boss-mods");
}

/* The point of the piped mode: a value is never shortened to fit a window
 * that does not exist. */
static void
test_table_never_truncates_when_piped(void)
{
	static const gchar *name =
		"DBM - Dragonflight (Requires Deadly Boss Mods) - DBM, and then some "
		"more text to push this well past any plausible terminal width";
	g_autoptr(WowamTable) table = NULL;
	g_autofree gchar *output = NULL;

	table = wowam_table_new();
	wowam_table_column(table, "ADDON", WOWAM_ALIGN_LEFT, WOWAM_STYLE_PLAIN, TRUE);
	wowam_table_row(table, name, NULL);

	output = capture(print_table, table);

	g_assert_nonnull(strstr(output, name));
	g_assert_null(strstr(output, "..."));
	g_assert_null(strstr(output, "\xe2\x80\xa6"));
}

/* An empty table prints nothing at all, not a lone header. */
static void
test_empty_table_prints_nothing(void)
{
	g_autoptr(WowamTable) table = NULL;
	g_autofree gchar *output = NULL;

	table = wowam_table_new();
	wowam_table_column(table, "ADDON", WOWAM_ALIGN_LEFT, WOWAM_STYLE_PLAIN, FALSE);

	output = capture(print_table, table);
	g_assert_cmpstr(output, ==, "");
	g_assert_cmpuint(wowam_table_rows(table), ==, 0);
	g_assert_cmpuint(strlen(output), ==, 0);
}

/* A row with fewer cells than columns pads rather than reading past the
 * caller's NULL. */
static void
test_short_row_is_padded(void)
{
	g_autoptr(WowamTable) table = NULL;
	g_autofree gchar *output = NULL;
	g_auto(GStrv) lines = NULL;

	table = wowam_table_new();
	wowam_table_column(table, "A", WOWAM_ALIGN_LEFT, WOWAM_STYLE_PLAIN, FALSE);
	wowam_table_column(table, "B", WOWAM_ALIGN_LEFT, WOWAM_STYLE_PLAIN, FALSE);
	wowam_table_column(table, "C", WOWAM_ALIGN_LEFT, WOWAM_STYLE_PLAIN, FALSE);
	wowam_table_row(table, "one", NULL);

	output = capture(print_table, table);
	lines = g_strsplit(output, "\n", -1);
	g_assert_cmpstr(lines[1], ==, "one\t-\t-");
}

/* No line ends in a space - that is padding, and it only shows up in diffs
 * and in captured output.  A trailing *tab* is a different thing: it is the
 * empty final field, and removing it would change a two-column row into a
 * one-column row for anything splitting on tabs.  So the field count has to
 * stay constant across every row, empty cells included. */
static void
test_piped_rows_keep_their_field_count(void)
{
	g_autoptr(WowamTable) table = NULL;
	g_autofree gchar *output = NULL;
	g_auto(GStrv) lines = NULL;
	gsize i;

	table = wowam_table_new();
	wowam_table_column(table, "DIRECTORY", WOWAM_ALIGN_LEFT, WOWAM_STYLE_PLAIN, FALSE);
	wowam_table_column(table, "NOTE", WOWAM_ALIGN_LEFT, WOWAM_STYLE_WARN, TRUE);
	wowam_table_row(table, "_retail_", "", NULL);
	wowam_table_row(table, "_classic_era_", "a note", NULL);

	output = capture(print_table, table);
	lines = g_strsplit(output, "\n", -1);

	/* Header plus two rows, then the empty tail from the final newline. */
	g_assert_cmpstr(lines[1], ==, "_retail_\t");
	g_assert_cmpstr(lines[2], ==, "_classic_era_\ta note");

	for (i = 0; NULL != lines[i]; i++) {
		g_auto(GStrv) cells = NULL;
		gsize length = strlen(lines[i]);

		if (0 == length) {
			continue;
		}

		g_assert_cmpint(lines[i][length - 1], !=, ' ');

		cells = g_strsplit(lines[i], "\t", -1);
		g_assert_cmpuint(g_strv_length(cells), ==, 2);
	}
}

static void
test_format_count(void)
{
	g_autofree gchar *small = wowam_format_count(999);
	g_autofree gchar *thousands = wowam_format_count(24292);
	g_autofree gchar *millions = wowam_format_count(35106668);
	g_autofree gchar *billions = wowam_format_count(636400000000LL);
	g_autofree gchar *zero = wowam_format_count(0);
	g_autofree gchar *negative = wowam_format_count(-1);

	g_assert_cmpstr(small, ==, "999");
	g_assert_cmpstr(thousands, ==, "24.3K");
	g_assert_cmpstr(millions, ==, "35.1M");
	g_assert_cmpstr(billions, ==, "636.4B");
	g_assert_cmpstr(zero, ==, "0");
	g_assert_cmpstr(negative, ==, "-");
}

/* LC_NUMERIC is pinned to C in main precisely so this holds everywhere. */
static void
test_format_count_uses_a_decimal_point(void)
{
	g_autofree gchar *value = NULL;

	value = wowam_format_count(5912206);
	g_assert_nonnull(strchr(value, '.'));
	g_assert_null(strchr(value, ','));
}

static void
test_format_path(void)
{
	const gchar *home = g_get_home_dir();
	g_autofree gchar *inside = NULL;
	g_autofree gchar *shortened = NULL;
	g_autofree gchar *elsewhere = NULL;
	g_autofree gchar *exact = NULL;
	g_autofree gchar *lookalike = NULL;
	g_autofree gchar *prefix = NULL;

	inside = g_build_filename(home, "Games", "wow", NULL);
	shortened = wowam_format_path(inside);
	g_assert_cmpstr(shortened, ==, "~/Games/wow");

	exact = wowam_format_path(home);
	g_assert_cmpstr(exact, ==, "~");

	/* A different path that merely starts with the same characters must not
	 * be rewritten. */
	prefix = g_strconcat(home, "-other/wow", NULL);
	lookalike = wowam_format_path(prefix);
	g_assert_cmpstr(lookalike, ==, prefix);

	elsewhere = wowam_format_path("/opt/World of Warcraft");
	g_assert_cmpstr(elsewhere, ==, "/opt/World of Warcraft");
}

static void
test_format_elide(void)
{
	g_autofree gchar *fits = NULL;
	g_autofree gchar *elided = NULL;
	g_autofree gchar *unlimited = NULL;
	g_autofree gchar *empty = NULL;

	fits = wowam_format_elide("short", 40);
	g_assert_cmpstr(fits, ==, "short");

	/* Width 0 means "no limit", which is the piped case. */
	unlimited = wowam_format_elide("a rather long value indeed", 0);
	g_assert_cmpstr(unlimited, ==, "a rather long value indeed");

	empty = wowam_format_elide(NULL, 20);
	g_assert_cmpstr(empty, ==, "");

	/* The middle goes, so both ends stay recognisable - which is the whole
	 * point for a path. */
	elided = wowam_format_elide("/home/zach/.var/app/com.valvesoftware.Steam/"
	                            "steamapps/World of Warcraft", 40);
	g_assert_cmpint((gint)g_utf8_strlen(elided, -1), <=, 40);
	g_assert_true(g_str_has_prefix(elided, "/home"));
	g_assert_true(g_str_has_suffix(elided, "World of Warcraft"));
}

/* A multibyte value must not be cut mid-character. */
static void
test_elide_is_character_safe(void)
{
	static const gchar *text =
		"소지품소지품소지품소지품소지품소지품소지품소지품";
	g_autofree gchar *elided = NULL;

	g_assert_true(g_utf8_validate(text, -1, NULL));

	elided = wowam_format_elide(text, 12);
	g_assert_true(g_utf8_validate(elided, -1, NULL));
	g_assert_cmpint((gint)g_utf8_strlen(elided, -1), <=, 12);
}

int
main(
    int     argc,
    char  **argv
){
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/format/not-a-terminal", test_not_a_terminal_when_piped);
	g_test_add_func("/format/no-colour", test_no_colour_when_piped);
	g_test_add_func("/format/count", test_format_count);
	g_test_add_func("/format/count-decimal-point",
	                test_format_count_uses_a_decimal_point);
	g_test_add_func("/format/path", test_format_path);
	g_test_add_func("/format/elide", test_format_elide);
	g_test_add_func("/format/elide-character-safe", test_elide_is_character_safe);
	g_test_add_func("/table/tab-separated", test_table_is_tab_separated);
	g_test_add_func("/table/no-truncation-when-piped",
	                test_table_never_truncates_when_piped);
	g_test_add_func("/table/empty", test_empty_table_prints_nothing);
	g_test_add_func("/table/short-row", test_short_row_is_padded);
	g_test_add_func("/table/field-count", test_piped_rows_keep_their_field_count);

	return g_test_run();
}
