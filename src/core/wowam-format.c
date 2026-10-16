/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-format.c - aligned, optionally coloured terminal output */

/* Output has two shapes rather than one.  On a terminal, columns are padded
 * to align, over-long cells are truncated to fit the window, colour marks the
 * parts worth scanning for, and blocks are indented.  Piped, every column is
 * separated by a single tab, nothing is truncated and nothing is indented -
 * so `wowam search ... | cut -f2` works and no value is ever lost to the
 * width of somebody's window.
 *
 * That split is also what keeps the integration suite honest: it captures
 * output through a pipe, so it sees the complete, unstyled text. */

#include "wowam.h"

#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* Fall back to the classic terminal width when the window size is
 * unavailable but stdout is still a terminal. */
#define FALLBACK_WIDTH      (80)

/* A shrinkable column is never squeezed below this, because a column of
 * nothing but ellipses tells the reader less than a wrapped line would. */
#define MIN_COLUMN_WIDTH    (10)

#define INDENT              "  "
#define COLUMN_GAP          (2)

typedef struct {
	gchar      *title;
	WowamAlign  align;
	WowamStyle  style;
	gboolean    shrinkable;
	gint        width;      /* resolved during printing */
} Column;

struct _WowamTable {
	GPtrArray  *columns;    /* Column * */
	GPtrArray  *rows;       /* GPtrArray * of gchar * */
};

/* Defined with the table code below, but needed by the field printer above
 * it. */
static gchar *
fit_to_width(
    const gchar    *text,
    gint            width
);

static gboolean format_is_terminal = FALSE;
static gboolean format_use_colour = FALSE;
static gint format_width = 0;       /* 0 means unlimited */
static gboolean format_ready = FALSE;
static const gchar *format_ellipsis = "...";

/* SGR sequences, chosen to stay legible on both light and dark backgrounds:
 * no bright-white or bright-black, which vanish on one or the other. */
static const gchar *
style_escape(
    WowamStyle  style
){
	switch (style) {
	case WOWAM_STYLE_HEADER:
		return "\033[1;4m";     /* bold underline */

	case WOWAM_STYLE_KEY:
		return "\033[36m";      /* cyan */

	case WOWAM_STYLE_DIM:
		return "\033[2m";

	case WOWAM_STYLE_NAME:
		return "\033[1m";

	case WOWAM_STYLE_ID:
		return "\033[35m";      /* magenta */

	case WOWAM_STYLE_GOOD:
		return "\033[32m";

	case WOWAM_STYLE_WARN:
		return "\033[33m";

	case WOWAM_STYLE_BAD:
		return "\033[31m";

	case WOWAM_STYLE_PLAIN:
	default:
		return NULL;
	}
}

void
wowam_format_init(void)
{
	const gchar *requested;
	const gchar *term;
	const gchar *columns;

	if (format_ready) {
		return;
	}

	format_ready = TRUE;
	format_is_terminal = (1 == isatty(STDOUT_FILENO));

	/* U+2026 only outside a single-byte locale, where it would arrive as a
	 * replacement character and read as corruption. */
	if (g_get_charset(NULL)) {
		format_ellipsis = "\xe2\x80\xa6";
	}

	term = g_getenv("TERM");
	format_use_colour = format_is_terminal
		&& (NULL == g_getenv("NO_COLOR"))
		&& (NULL == term || 0 != g_strcmp0(term, "dumb"));

	/* An explicit choice wins over the detection, which is what a script
	 * that wants colour in a pipe, or no colour in a terminal, needs. */
	requested = g_getenv("WOWAM_COLOR");
	if (NULL != requested) {
		if (0 == g_ascii_strcasecmp(requested, "always")
		    || 0 == g_ascii_strcasecmp(requested, "1")) {
			format_use_colour = TRUE;
		} else if (0 == g_ascii_strcasecmp(requested, "never")
		           || 0 == g_ascii_strcasecmp(requested, "0")) {
			format_use_colour = FALSE;
		}
	}

	if (!format_is_terminal) {
		format_width = 0;
		return;
	}

	columns = g_getenv("COLUMNS");
	if (NULL != columns) {
		format_width = (gint)g_ascii_strtoll(columns, NULL, 10);
	}

	if (format_width <= 0) {
		struct winsize size;

		if (0 == ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) && size.ws_col > 0) {
			format_width = size.ws_col;
		} else {
			format_width = FALLBACK_WIDTH;
		}
	}
}

gboolean
wowam_format_is_terminal(void)
{
	wowam_format_init();
	return format_is_terminal;
}

gchar *
wowam_style(
    WowamStyle      style,
    const gchar    *text
){
	const gchar *escape;

	wowam_format_init();

	if (NULL == text) {
		text = "";
	}

	escape = format_use_colour ? style_escape(style) : NULL;
	if (NULL == escape) {
		return g_strdup(text);
	}

	return g_strconcat(escape, text, "\033[0m", NULL);
}

void
wowam_print_line(
    WowamStyle      style,
    const gchar    *format,
    ...
){
	g_autofree gchar *message = NULL;
	g_autofree gchar *styled = NULL;
	va_list arguments;

	wowam_format_init();

	va_start(arguments, format);
	message = g_strdup_vprintf(format, arguments);
	va_end(arguments);

	styled = wowam_style(style, message);
	wowam_say("%s%s", format_is_terminal ? INDENT : "", styled);
}

void
wowam_print_field(
    const gchar    *key,
    gint            key_width,
    const gchar    *format,
    ...
){
	g_autofree gchar *message = NULL;
	g_autofree gchar *styled_key = NULL;
	g_autofree gchar *padded = NULL;
	va_list arguments;

	wowam_format_init();

	va_start(arguments, format);
	message = g_strdup_vprintf(format, arguments);
	va_end(arguments);

	/* Piped output keeps the colon form so that a field line is still one
	 * obvious key/value pair to a reader or a grep. */
	if (!format_is_terminal) {
		g_print("%s: %*s%s\n", key,
		        (gint)MAX(0, key_width - (gint)strlen(key)), "", message);
		return;
	}

	padded = g_strdup_printf("%-*s", key_width, key);
	styled_key = wowam_style(WOWAM_STYLE_KEY, padded);

	{
		/* Indent, the key, and the two spaces between. */
		gint room = format_width - (gint)strlen(INDENT) - key_width - 2;
		g_autofree gchar *fitted = fit_to_width(message, MAX(room, MIN_COLUMN_WIDTH));

		g_print("%s%s  %s\n", INDENT, styled_key, fitted);
	}
}

void
wowam_print_rule(void)
{
	wowam_format_init();

	if (format_is_terminal) {
		wowam_say("%s", "");
	}
}

gchar *
wowam_format_path(
    const gchar    *path
){
	const gchar *home;
	gsize length;

	if (NULL == path) {
		return g_strdup("");
	}

	home = g_get_home_dir();
	if (NULL == home || '\0' == home[0]) {
		return g_strdup(path);
	}

	length = strlen(home);
	if (0 != strncmp(path, home, length)) {
		return g_strdup(path);
	}

	if ('\0' == path[length]) {
		return g_strdup("~");
	}

	if ('/' != path[length]) {
		return g_strdup(path);
	}

	return g_strconcat("~", path + length, NULL);
}

gchar *
wowam_format_count(
    gint64          value
){
	if (value < 0) {
		return g_strdup("-");
	}

	if (value < 1000) {
		return g_strdup_printf("%" G_GINT64_FORMAT, value);
	}

	if (value < 1000000) {
		return g_strdup_printf("%.1fK", (gdouble)value / 1000.0);
	}

	if (value < 1000000000) {
		return g_strdup_printf("%.1fM", (gdouble)value / 1000000.0);
	}

	return g_strdup_printf("%.1fB", (gdouble)value / 1000000000.0);
}

/* --------------------------------------------------------------------------
 * Tables
 * -------------------------------------------------------------------------- */

static void
column_free(
    gpointer    data
){
	Column *column = data;

	g_free(column->title);
	g_free(column);
}

WowamTable *
wowam_table_new(void)
{
	WowamTable *table;

	wowam_format_init();

	table = g_new0(WowamTable, 1);
	table->columns = g_ptr_array_new_with_free_func(column_free);
	table->rows = g_ptr_array_new_with_free_func(
		(GDestroyNotify)g_ptr_array_unref);
	return table;
}

void
wowam_table_free(
    WowamTable *table
){
	if (NULL == table) {
		return;
	}

	g_ptr_array_unref(table->columns);
	g_ptr_array_unref(table->rows);
	g_free(table);
}

void
wowam_table_column(
    WowamTable     *table,
    const gchar    *title,
    WowamAlign      align,
    WowamStyle      style,
    gboolean        shrinkable
){
	Column *column;

	g_return_if_fail(table != NULL);
	g_return_if_fail(title != NULL);

	column = g_new0(Column, 1);
	column->title = g_strdup(title);
	column->align = align;
	column->style = style;
	column->shrinkable = shrinkable;
	g_ptr_array_add(table->columns, column);
}

void
wowam_table_row(
    WowamTable     *table,
    ...
){
	GPtrArray *row;
	va_list arguments;
	guint i;

	g_return_if_fail(table != NULL);

	row = g_ptr_array_new_with_free_func(g_free);
	va_start(arguments, table);

	for (i = 0; i < table->columns->len; i++) {
		const gchar *value = va_arg(arguments, const gchar *);

		/* Stop early rather than read past the caller's NULL: a row with
		 * fewer cells than columns pads with em dashes below. */
		if (NULL == value) {
			break;
		}

		g_ptr_array_add(row, g_strdup(value));
	}

	va_end(arguments);
	g_ptr_array_add(table->rows, row);
}

/* Compares two cells the way a reader expects a list of addon names to be
 * ordered: case is ignored, and a run of digits counts as one number rather
 * than as characters, so Phase2 comes before Phase10.
 *
 * The text between digit runs is compared with g_utf8_collate(), because
 * addon names are not all ASCII and a byte comparison would order accented
 * letters by their encoding. */
static gint
compare_naturally(
    const gchar    *left,
    const gchar    *right
){
	if (NULL == left) {
		return (NULL == right) ? 0 : -1;
	}

	if (NULL == right) {
		return 1;
	}

	while ('\0' != *left && '\0' != *right) {
		if (g_ascii_isdigit(*left) && g_ascii_isdigit(*right)) {
			const gchar *left_end = left;
			const gchar *right_end = right;
			gsize left_digits;
			gsize right_digits;

			/* Leading zeros carry no value, so skip them before measuring;
			 * 007 and 7 are the same number. */
			while ('0' == *left) {
				left++;
			}

			while ('0' == *right) {
				right++;
			}

			left_end = left;
			right_end = right;

			while (g_ascii_isdigit(*left_end)) {
				left_end++;
			}

			while (g_ascii_isdigit(*right_end)) {
				right_end++;
			}

			left_digits = (gsize)(left_end - left);
			right_digits = (gsize)(right_end - right);

			/* More digits means a larger number once zeros are gone. */
			if (left_digits != right_digits) {
				return (left_digits < right_digits) ? -1 : 1;
			}

			if (left_digits > 0) {
				gint ordering = strncmp(left, right, left_digits);

				if (0 != ordering) {
					return ordering;
				}
			}

			left = left_end;
			right = right_end;
			continue;
		}

		/* One non-digit run from each side, collated as text. */
		{
			const gchar *left_end = left;
			const gchar *right_end = right;
			g_autofree gchar *left_part = NULL;
			g_autofree gchar *right_part = NULL;
			g_autofree gchar *left_key = NULL;
			g_autofree gchar *right_key = NULL;
			gint ordering;

			while ('\0' != *left_end && !g_ascii_isdigit(*left_end)) {
				left_end++;
			}

			while ('\0' != *right_end && !g_ascii_isdigit(*right_end)) {
				right_end++;
			}

			left_part = g_strndup(left, (gsize)(left_end - left));
			right_part = g_strndup(right, (gsize)(right_end - right));
			left_key = g_utf8_casefold(left_part, -1);
			right_key = g_utf8_casefold(right_part, -1);

			ordering = g_utf8_collate(left_key, right_key);
			if (0 != ordering) {
				return ordering;
			}

			left = left_end;
			right = right_end;
		}
	}

	if ('\0' == *left) {
		return ('\0' == *right) ? 0 : -1;
	}

	return 1;
}

/* The column wowam_table_sort() was asked to order by, read by the
 * comparator.  A single command prints one table at a time and never from
 * more than one thread, so a file scoped value is enough and keeps the
 * comparator usable with g_ptr_array_sort(). */
static guint sort_column = 0;

static gint
compare_rows(
    gconstpointer   left,
    gconstpointer   right
){
	GPtrArray *left_row = *(GPtrArray * const *)left;
	GPtrArray *right_row = *(GPtrArray * const *)right;
	const gchar *left_cell = NULL;
	const gchar *right_cell = NULL;
	gint ordering;

	if (sort_column < left_row->len) {
		left_cell = g_ptr_array_index(left_row, sort_column);
	}

	if (sort_column < right_row->len) {
		right_cell = g_ptr_array_index(right_row, sort_column);
	}

	ordering = compare_naturally(left_cell, right_cell);
	if (0 != ordering) {
		return ordering;
	}

	/* Two rows that read the same in that column still need a fixed order,
	 * or the output changes between runs for no reason. */
	return g_strcmp0(left_cell, right_cell);
}

/**
 * wowam_table_sort:
 * @table: the table
 * @column: which declared column to order by
 *
 * Orders the rows by @column.  Out of range columns are ignored rather than
 * treated as an error, so a caller does not have to re-check its own column
 * list.
 */
void
wowam_table_sort(
    WowamTable     *table,
    guint           column
){
	g_return_if_fail(table != NULL);

	if (column >= table->columns->len) {
		return;
	}

	sort_column = column;
	g_ptr_array_sort(table->rows, compare_rows);
}

guint
wowam_table_rows(
    WowamTable *table
){
	g_return_val_if_fail(table != NULL, 0);

	return table->rows->len;
}

static const gchar *
row_cell(
    GPtrArray      *row,
    guint           index
){
	if (index >= row->len) {
		return "-";
	}

	return g_ptr_array_index(row, index);
}

/* Truncates to @width display characters, ending in an ellipsis.  Works in
 * characters rather than bytes so a multibyte name is not cut mid-sequence. */
static gchar *
fit_to_width(
    const gchar    *text,
    gint            width
){
	glong length;
	glong marker;

	length = g_utf8_strlen(text, -1);
	if (length <= width) {
		return g_strdup(text);
	}

	marker = g_utf8_strlen(format_ellipsis, -1);
	if (width <= marker) {
		return g_strdup(format_ellipsis);
	}

	{
		g_autofree gchar *cut = NULL;

		cut = g_utf8_substring(text, 0, width - marker);
		return g_strconcat(cut, format_ellipsis, NULL);
	}
}

gint
wowam_format_width(void)
{
	wowam_format_init();
	return format_width;
}

gchar *
wowam_format_elide(
    const gchar    *text,
    gint            width
){
	glong length;
	glong marker;
	glong head;
	glong tail;
	g_autofree gchar *start = NULL;
	g_autofree gchar *end = NULL;

	wowam_format_init();

	if (NULL == text) {
		return g_strdup("");
	}

	length = g_utf8_strlen(text, -1);
	if (width <= 0 || length <= width) {
		return g_strdup(text);
	}

	marker = g_utf8_strlen(format_ellipsis, -1);
	if (width <= marker + 2) {
		return fit_to_width(text, width);
	}

	/* Favour the tail: for a path the leaf identifies the thing, while the
	 * middle is the part nobody reads. */
	tail = (width - marker) * 2 / 3;
	head = width - marker - tail;

	start = g_utf8_substring(text, 0, head);
	end = g_utf8_substring(text, length - tail, length);
	return g_strconcat(start, format_ellipsis, end, NULL);
}

/* Resolves every column's width from its content, then, on a terminal too
 * narrow for the result, takes width back from the shrinkable columns - the
 * widest first, so the table narrows evenly instead of destroying one
 * column. */
static void
resolve_widths(
    WowamTable *table
){
	gint available;
	gint total;
	guint i;

	for (i = 0; i < table->columns->len; i++) {
		Column *column = g_ptr_array_index(table->columns, i);
		guint row;

		column->width = (gint)g_utf8_strlen(column->title, -1);

		for (row = 0; row < table->rows->len; row++) {
			GPtrArray *cells = g_ptr_array_index(table->rows, row);
			gint length = (gint)g_utf8_strlen(row_cell(cells, i), -1);

			if (length > column->width) {
				column->width = length;
			}
		}
	}

	if (0 == format_width) {
		return;
	}

	available = format_width - (gint)strlen(INDENT)
		- (COLUMN_GAP * ((gint)table->columns->len - 1));

	for (;;) {
		Column *widest = NULL;

		total = 0;
		for (i = 0; i < table->columns->len; i++) {
			total += ((Column *)g_ptr_array_index(table->columns, i))->width;
		}

		if (total <= available) {
			return;
		}

		for (i = 0; i < table->columns->len; i++) {
			Column *column = g_ptr_array_index(table->columns, i);

			if (!column->shrinkable || column->width <= MIN_COLUMN_WIDTH) {
				continue;
			}

			if (NULL == widest || column->width > widest->width) {
				widest = column;
			}
		}

		/* Nothing left to give: print wide and let the terminal wrap, which
		 * is less bad than silently dropping characters. */
		if (NULL == widest) {
			return;
		}

		widest->width--;
	}
}

void
wowam_table_print(
    WowamTable *table
){
	g_autoptr(GString) line = NULL;
	guint i;
	guint row;

	g_return_if_fail(table != NULL);

	wowam_format_init();

	if (0 == table->rows->len) {
		return;
	}

	resolve_widths(table);
	line = g_string_new(NULL);

	/* Header */
	g_string_truncate(line, 0);
	if (format_is_terminal) {
		g_string_append(line, INDENT);
	}

	for (i = 0; i < table->columns->len; i++) {
		Column *column = g_ptr_array_index(table->columns, i);

		if (i > 0) {
			g_string_append(line, format_is_terminal ? "  " : "\t");
		}

		if (format_is_terminal) {
			g_autofree gchar *padded = NULL;
			g_autofree gchar *styled = NULL;

			if (WOWAM_ALIGN_RIGHT == column->align) {
				padded = g_strdup_printf("%*s", column->width, column->title);
			} else if (i + 1 < table->columns->len) {
				padded = g_strdup_printf("%-*s", column->width, column->title);
			} else {
				padded = g_strdup(column->title);
			}

			styled = wowam_style(WOWAM_STYLE_HEADER, padded);
			g_string_append(line, styled);
		} else {
			g_string_append(line, column->title);
		}
	}

	while (line->len > 0 && ' ' == line->str[line->len - 1]) {
		g_string_truncate(line, line->len - 1);
	}

	g_print("%s\n", line->str);

	/* Rows */
	for (row = 0; row < table->rows->len; row++) {
		GPtrArray *cells = g_ptr_array_index(table->rows, row);

		g_string_truncate(line, 0);
		if (format_is_terminal) {
			g_string_append(line, INDENT);
		}

		for (i = 0; i < table->columns->len; i++) {
			Column *column = g_ptr_array_index(table->columns, i);
			const gchar *value = row_cell(cells, i);

			if (i > 0) {
				g_string_append(line, format_is_terminal ? "  " : "\t");
			}

			if (!format_is_terminal) {
				g_string_append(line, value);
				continue;
			}

			{
				g_autofree gchar *fitted = fit_to_width(value, column->width);
				glong shown = g_utf8_strlen(fitted, -1);
				gint pad = column->width - (gint)shown;

				/* An empty cell contributes nothing, not even an escape
				 * sequence: a trailing reset would survive the whitespace
				 * trim below and leave the line padded. */
				if (0 == shown) {
					if (i + 1 < table->columns->len) {
						g_string_append_printf(line, "%*s", MAX(0, pad), "");
					}

					continue;
				}

				{
					g_autofree gchar *styled = NULL;

					styled = wowam_style(column->style, fitted);

					if (WOWAM_ALIGN_RIGHT == column->align) {
						g_string_append_printf(line, "%*s%s",
						                       MAX(0, pad), "", styled);
					} else {
						/* Pad after the styled text so printf does not count
						 * the invisible bytes. */
						g_string_append(line, styled);

						if (i + 1 < table->columns->len) {
							g_string_append_printf(line, "%*s", MAX(0, pad), "");
						}
					}
				}
			}
		}

		while (line->len > 0 && ' ' == line->str[line->len - 1]) {
			g_string_truncate(line, line->len - 1);
		}

		g_print("%s\n", line->str);
	}
}
