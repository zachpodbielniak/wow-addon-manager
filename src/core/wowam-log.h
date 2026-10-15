/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-log.h - message output and prompting */

#ifndef WOWAM_LOG_H
#define WOWAM_LOG_H

#if !defined(WOWAM_INSIDE) && !defined(WOWAM_COMPILATION)
#error "Only <wowam.h> can be included directly."
#endif

#include <glib.h>

#include "wowam-types.h"

G_BEGIN_DECLS

#define WOWAM_PROGRAM_NAME "wowam"

void
wowam_log_configure(
    gboolean    quiet,
    gboolean    verbose,
    gboolean    assume_yes,
    gboolean    dry_run
);

gboolean
wowam_log_is_verbose(void);

/* Progress output, suppressed by --quiet.  Goes to stdout. */
void
wowam_say(
    const gchar    *format,
    ...
) G_GNUC_PRINTF(1, 2);

/* Diagnostics, shown only with --verbose.  Goes to stderr. */
void
wowam_debug(
    const gchar    *format,
    ...
) G_GNUC_PRINTF(1, 2);

/* Non-fatal problems.  Always shown, on stderr. */
void
wowam_warn(
    const gchar    *format,
    ...
) G_GNUC_PRINTF(1, 2);

/* Reports an error on stderr.  Callers return a failure status afterwards;
 * nothing here exits the process, so cleanup still runs. */
void
wowam_error(
    const gchar    *format,
    ...
) G_GNUC_PRINTF(1, 2);

/* Asks a yes/no question.  Always true under --yes or --dry-run, and false
 * when there is nobody to ask. */
gboolean
wowam_confirm(
    const gchar    *format,
    ...
) G_GNUC_PRINTF(1, 2);

G_END_DECLS

#endif /* WOWAM_LOG_H */
