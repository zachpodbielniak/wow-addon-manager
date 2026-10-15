/* wowam-log.h - message output and prompting.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */

#ifndef WOWAM_LOG_H
#define WOWAM_LOG_H

#include <glib.h>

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
