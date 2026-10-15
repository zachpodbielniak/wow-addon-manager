/* wowam-log.c - message output and prompting.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */

#include "wowam-log.h"

#include <stdio.h>
#include <unistd.h>

/* Verbosity is a property of the run rather than of any one subsystem, so it
 * lives here and is set once from the parsed command line. */
static gboolean log_quiet = FALSE;
static gboolean log_verbose = FALSE;
static gboolean log_assume_yes = FALSE;
static gboolean log_dry_run = FALSE;

void
wowam_log_configure(
    gboolean    quiet,
    gboolean    verbose,
    gboolean    assume_yes,
    gboolean    dry_run
){
	log_quiet = quiet;
	log_verbose = verbose;
	log_assume_yes = assume_yes;
	log_dry_run = dry_run;
}

gboolean
wowam_log_is_verbose(void)
{
	return log_verbose;
}

void
wowam_say(
    const gchar    *format,
    ...
){
	g_autofree gchar *message = NULL;
	va_list arguments;

	if (log_quiet) {
		return;
	}

	va_start(arguments, format);
	message = g_strdup_vprintf(format, arguments);
	va_end(arguments);

	g_print("%s\n", message);
}

void
wowam_debug(
    const gchar    *format,
    ...
){
	g_autofree gchar *message = NULL;
	va_list arguments;

	if (!log_verbose) {
		return;
	}

	va_start(arguments, format);
	message = g_strdup_vprintf(format, arguments);
	va_end(arguments);

	g_printerr("%s: %s\n", WOWAM_PROGRAM_NAME, message);
}

void
wowam_warn(
    const gchar    *format,
    ...
){
	g_autofree gchar *message = NULL;
	va_list arguments;

	va_start(arguments, format);
	message = g_strdup_vprintf(format, arguments);
	va_end(arguments);

	g_printerr("%s: %s\n", WOWAM_PROGRAM_NAME, message);
}

void
wowam_error(
    const gchar    *format,
    ...
){
	g_autofree gchar *message = NULL;
	va_list arguments;

	va_start(arguments, format);
	message = g_strdup_vprintf(format, arguments);
	va_end(arguments);

	g_printerr("%s: %s\n", WOWAM_PROGRAM_NAME, message);
}

gboolean
wowam_confirm(
    const gchar    *format,
    ...
){
	g_autofree gchar *message = NULL;
	va_list arguments;
	gchar buffer[32];

	if (log_assume_yes || log_dry_run) {
		return TRUE;
	}

	/* Without a terminal there is nobody to answer, and guessing yes would
	 * delete files in a script that never asked to be interactive. */
	if (!isatty(STDIN_FILENO)) {
		return FALSE;
	}

	va_start(arguments, format);
	message = g_strdup_vprintf(format, arguments);
	va_end(arguments);

	g_print("%s [y/N] ", message);
	(void)fflush(stdout);

	if (NULL == fgets(buffer, sizeof(buffer), stdin)) {
		return FALSE;
	}

	g_strstrip(buffer);
	return (0 == g_ascii_strcasecmp(buffer, "y"))
	    || (0 == g_ascii_strcasecmp(buffer, "yes"));
}
