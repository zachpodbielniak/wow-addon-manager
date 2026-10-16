/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-format.h - aligned, optionally coloured terminal output */

#ifndef WOWAM_FORMAT_H
#define WOWAM_FORMAT_H

#if !defined(WOWAM_INSIDE) && !defined(WOWAM_COMPILATION)
#error "Only <wowam.h> can be included directly."
#endif

#include <glib.h>

#include "wowam-types.h"

G_BEGIN_DECLS

typedef enum {
	WOWAM_STYLE_PLAIN,
	WOWAM_STYLE_HEADER,
	WOWAM_STYLE_KEY,
	WOWAM_STYLE_DIM,
	WOWAM_STYLE_NAME,
	WOWAM_STYLE_ID,
	WOWAM_STYLE_GOOD,
	WOWAM_STYLE_WARN,
	WOWAM_STYLE_BAD
} WowamStyle;

typedef enum {
	WOWAM_ALIGN_LEFT,
	WOWAM_ALIGN_RIGHT
} WowamAlign;

/* Decides once whether this run writes to a terminal, how wide it is, and
 * whether colour is wanted.  Call before any output. */
void
wowam_format_init(void);

/* TRUE when stdout is a terminal.  Piped output is deliberately plainer:
 * tab separated, unindented and never truncated, so it stays greppable and
 * loses no data. */
gboolean
wowam_format_is_terminal(void);

/* Wraps @text in the escape sequence for @style, or copies it unchanged when
 * colour is off. */
gchar *
wowam_style(
    WowamStyle      style,
    const gchar    *text
);

/* Prints one styled line, respecting --quiet.  Indented on a terminal. */
void
wowam_print_line(
    WowamStyle      style,
    const gchar    *format,
    ...
) G_GNUC_PRINTF(2, 3);

/* A "key   value" pair with the keys aligned across a block. */
void
wowam_print_field(
    const gchar    *key,
    gint            key_width,
    const gchar    *format,
    ...
) G_GNUC_PRINTF(3, 4);

/* A blank separator line, suppressed when not writing to a terminal so that
 * piped output has no stray blanks. */
void
wowam_print_rule(void);

/* Replaces a leading home directory with ~ for display. */
gchar *
wowam_format_path(
    const gchar    *path
);

/* Shortens @text to at most @width display characters by removing the middle,
 * which for a path keeps both the root and the leaf legible.  Returns a copy
 * unchanged when it already fits, or when @width is 0. */
gchar *
wowam_format_elide(
    const gchar    *text,
    gint            width
);

/* The usable width of the terminal, or 0 when stdout is not one. */
gint
wowam_format_width(void);

/* Abbreviates a large count: 35106668 becomes "35.1M". */
gchar *
wowam_format_count(
    gint64          value
);

/* --------------------------------------------------------------------------
 * Tables
 * -------------------------------------------------------------------------- */

typedef struct _WowamTable WowamTable;

WowamTable *
wowam_table_new(void);

void
wowam_table_free(
    WowamTable *table
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(WowamTable, wowam_table_free)

/* Declares a column.  @shrinkable columns give up width first when the table
 * is wider than the terminal; everything else keeps its natural width. */
void
wowam_table_column(
    WowamTable     *table,
    const gchar    *title,
    WowamAlign      align,
    WowamStyle      style,
    gboolean        shrinkable
);

/* Adds a row.  Takes one string per declared column, NULL terminated; a NULL
 * cell prints as an em dash. */
void
wowam_table_row(
    WowamTable     *table,
    ...
) G_GNUC_NULL_TERMINATED;

/* Orders the rows by the text in @column, case insensitively, with runs of
 * digits compared by value so Thing2 sorts before Thing10.  Call it once the
 * rows are in; declaring it is not enough, because some tables carry a
 * meaningful order of their own. */
void
wowam_table_sort(
    WowamTable     *table,
    guint           column
);

guint
wowam_table_rows(
    WowamTable *table
);

/* Prints the table, or nothing at all when it has no rows. */
void
wowam_table_print(
    WowamTable *table
);

G_END_DECLS

#endif /* WOWAM_FORMAT_H */
