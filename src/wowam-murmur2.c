/* wowam-murmur2.c - command line front end for CurseForge fingerprinting.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */

#include "murmur2.h"

#include <stdio.h>

#ifndef WOWAM_VERSION
#define WOWAM_VERSION "0.0.0-dev"
#endif

#define EXIT_OK         (0)
#define EXIT_FAILURE_   (1)
#define EXIT_USAGE      (2)

static gboolean  opt_raw        = FALSE;
static gboolean  opt_quiet      = FALSE;
static gboolean  opt_license    = FALSE;
static gboolean  opt_version    = FALSE;
static gint64    opt_seed       = (gint64)WOWAM_FINGERPRINT_SEED;
static gchar   **opt_files      = NULL;

static GOptionEntry entries[] = {
	{ "seed", 's', 0, G_OPTION_ARG_INT64, &opt_seed,
	  "Hash seed (default 1, as used by CurseForge)", "N" },
	{ "raw", 'r', 0, G_OPTION_ARG_NONE, &opt_raw,
	  "Hash the bytes verbatim, without stripping whitespace", NULL },
	{ "quiet", 'q', 0, G_OPTION_ARG_NONE, &opt_quiet,
	  "Print only the fingerprint, not the file name", NULL },
	{ "license", 0, 0, G_OPTION_ARG_NONE, &opt_license,
	  "Print licensing information and exit", NULL },
	{ "version", 0, 0, G_OPTION_ARG_NONE, &opt_version,
	  "Print the version and exit", NULL },
	{ G_OPTION_REMAINING, 0, 0, G_OPTION_ARG_FILENAME_ARRAY, &opt_files,
	  NULL, "FILE..." },
	{ NULL, 0, 0, 0, NULL, NULL, NULL }
};

static const gchar *description =
	"Prints the CurseForge fingerprint of each FILE: a MurmurHash2 with\n"
	"seed 1 over the file with every tab, line feed, carriage return and\n"
	"space removed.  These are the values POSTed to the CurseForge\n"
	"/v1/fingerprints/{gameId} endpoint to identify an installed addon.\n"
	"\n"
	"Examples:\n"
	"  # Fingerprint one addon's table of contents file\n"
	"  wowam-murmur2 '_retail_/Interface/AddOns/DBM-Core/DBM-Core.toc'\n"
	"\n"
	"  # Just the number, for use in a script\n"
	"  wowam-murmur2 -q DBM-Core/DBM-Core.toc\n"
	"\n"
	"  # Fingerprint every addon table of contents under a flavor\n"
	"  find _retail_/Interface/AddOns -name '*.toc' -exec wowam-murmur2 {} +\n"
	"\n"
	"  # Plain MurmurHash2, no whitespace stripping, seed 0\n"
	"  wowam-murmur2 --raw --seed 0 somefile.bin\n";

static const gchar *license_text =
	"wowam-murmur2 " WOWAM_VERSION "\n"
	"Copyright (C) 2026 Zach Podbielniak\n"
	"\n"
	"This program is free software: you can redistribute it and/or modify\n"
	"it under the terms of the GNU Affero General Public License as\n"
	"published by the Free Software Foundation, either version 3 of the\n"
	"License, or (at your option) any later version.\n"
	"\n"
	"This program is distributed in the hope that it will be useful, but\n"
	"WITHOUT ANY WARRANTY; without even the implied warranty of\n"
	"MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU\n"
	"Affero General Public License for more details.\n"
	"\n"
	"You should have received a copy of the GNU Affero General Public\n"
	"License along with this program.  If not, see\n"
	"<https://www.gnu.org/licenses/>.\n"
	"\n"
	"The MurmurHash2 round is derived from the reference implementation by\n"
	"Austin Appleby, which its author placed in the public domain.\n";

/* Hashes every file named on the command line, reporting each failure on
 * stderr but continuing so that one unreadable addon does not abort a scan of
 * the whole AddOns directory. */
static gint
fingerprint_files(
    gchar     **files,
    guint32     seed,
    gboolean    normalize,
    gboolean    quiet
){
	gint status;
	gsize i;

	status = EXIT_OK;
	for (i = 0; NULL != files[i]; i++) {
		g_autoptr(GError) error = NULL;
		guint32 fingerprint;

		fingerprint = 0;
		if (!wowam_murmur2_fingerprint_file(files[i], seed, normalize,
		                                   &fingerprint, &error)) {
			g_printerr("wowam-murmur2: %s\n", error->message);
			status = EXIT_FAILURE_;
			continue;
		}

		if (quiet) {
			g_print("%u\n", fingerprint);
		} else {
			g_print("%u\t%s\n", fingerprint, files[i]);
		}
	}

	return status;
}

int
main(
    int     argc,
    char  **argv
){
	g_autoptr(GOptionContext) context = NULL;
	g_autoptr(GError) error = NULL;

	context = g_option_context_new("FILE... - print CurseForge addon fingerprints");
	g_option_context_set_description(context, description);
	g_option_context_add_main_entries(context, entries, NULL);

	if (!g_option_context_parse(context, &argc, &argv, &error)) {
		g_printerr("wowam-murmur2: %s\n", error->message);
		return EXIT_USAGE;
	}

	if (opt_license) {
		g_print("%s", license_text);
		return EXIT_OK;
	}

	if (opt_version) {
		g_print("wowam-murmur2 %s\n", WOWAM_VERSION);
		return EXIT_OK;
	}

	if (NULL == opt_files || NULL == opt_files[0]) {
		g_autofree gchar *help = g_option_context_get_help(context, TRUE, NULL);

		g_printerr("wowam-murmur2: no input files\n\n%s", help);
		return EXIT_USAGE;
	}

	/* The seed is a 32 bit value; reject anything that would silently wrap so
	 * a typo does not produce a plausible looking but wrong fingerprint. */
	if (opt_seed < 0 || opt_seed > (gint64)G_MAXUINT32) {
		g_printerr("wowam-murmur2: seed must be between 0 and %u\n", G_MAXUINT32);
		return EXIT_USAGE;
	}

	return fingerprint_files(opt_files, (guint32)opt_seed, !opt_raw, opt_quiet);
}
