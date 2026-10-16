/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* main.c - wowam, a World of Warcraft addon manager for the CurseForge API */

#include "wowam.h"

#include <locale.h>
#include <stdio.h>

#define EXIT_OK             (0)
#define EXIT_FAILED         (1)
#define EXIT_USAGE          (2)

#define DEFAULT_PAGE_SIZE   (20)

typedef gboolean (*CommandFunction)(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
);

typedef struct {
	const gchar       *name;
	const gchar       *alias;
	CommandFunction    run;
} Command;

static const Command commands[] = {
	{ "detect",      NULL,        wowam_cmd_detect },
	{ "flavors",     NULL,        wowam_cmd_flavors },
	{ "search",      NULL,        wowam_cmd_search },
	{ "info",        NULL,        wowam_cmd_info },
	{ "install",     "add",       wowam_cmd_install },
	{ "backup",      NULL,        wowam_cmd_backup },
	{ "restore",     NULL,        wowam_cmd_restore },
	{ "sync",        NULL,        wowam_cmd_sync },
	{ "update",      "upgrade",   wowam_cmd_update },
	{ "outdated",    NULL,        wowam_cmd_outdated },
	{ "list",        "ls",        wowam_cmd_list },
	{ "remove",      "rm",        wowam_cmd_remove },
	{ "uninstall",   NULL,        wowam_cmd_remove },
	{ "adopt",       "scan",      wowam_cmd_adopt },
	{ "fingerprint", NULL,        wowam_cmd_fingerprint },
	{ NULL,          NULL,        NULL }
};

static WowamApp application;

static gboolean  opt_version = FALSE;
static gboolean  opt_license = FALSE;
static gchar   **opt_remaining = NULL;

static GOptionEntry entries[] = {
	{ "host", 'H', 0, G_OPTION_ARG_STRING, &application.opt_host,
	  "Manage the installation on this ssh destination", "DEST" },
	{ "wow-path", 'p', 0, G_OPTION_ARG_FILENAME, &application.opt_wow_path,
	  "World of Warcraft installation directory", "DIR" },
	{ "flavor", 'f', 0, G_OPTION_ARG_STRING, &application.opt_flavor,
	  "Flavor to act on (key or _directory_ name)", "NAME" },
	{ "from", 0, 0, G_OPTION_ARG_STRING, &application.opt_from,
	  "sync: source host, or 'local' (default: the configured host)", "DEST" },
	{ "to", 0, 0, G_OPTION_ARG_STRING, &application.opt_to,
	  "sync: destination host, or 'local'", "DEST" },
	{ "from-path", 0, 0, G_OPTION_ARG_FILENAME, &application.opt_from_path,
	  "sync: installation directory on the source", "DIR" },
	{ "to-path", 0, 0, G_OPTION_ARG_FILENAME, &application.opt_to_path,
	  "sync: installation directory on the destination", "DIR" },
	{ "type-id", 't', 0, G_OPTION_ARG_INT, &application.opt_type_id,
	  "Override the gameVersionTypeId for the flavor", "N" },
	{ "page-size", 's', 0, G_OPTION_ARG_INT, &application.opt_page_size,
	  "Results per page for search (default 20)", "N" },
	{ "parallel", 'j', 0, G_OPTION_ARG_INT, &application.opt_parallel,
	  "Archives to download at once (default 4; 0 or 1 downloads one at a time)",
	  "N" },
	{ "allow-web-download", 0, 0, G_OPTION_ARG_NONE,
	  &application.opt_allow_web_download,
	  "Fetch files the API refuses to serve through curseforge.com", NULL },
	{ "dry-run", 'n', 0, G_OPTION_ARG_NONE, &application.dry_run,
	  "Report what would change, touch nothing", NULL },
	{ "yes", 'y', 0, G_OPTION_ARG_NONE, &application.assume_yes,
	  "Do not prompt before deleting folders", NULL },
	{ "quiet", 'q', 0, G_OPTION_ARG_NONE, &application.quiet,
	  "Only errors", NULL },
	{ "verbose", 'v', 0, G_OPTION_ARG_NONE, &application.verbose,
	  "Log every request and file operation", NULL },

	{ "addon", 'a', 0, G_OPTION_ARG_NONE, &application.fingerprint_addon,
	  "fingerprint: hash an addon folder from its .toc manifests", NULL },
	{ "folder", 'd', 0, G_OPTION_ARG_NONE, &application.fingerprint_folder,
	  "fingerprint: hash an addon folder by file extension instead", NULL },
	{ "extensions", 'e', 0, G_OPTION_ARG_STRING, &application.fingerprint_extensions,
	  "fingerprint: extensions --folder counts (default toc,lua)", "LIST" },
	{ "no-recurse", 0, 0, G_OPTION_ARG_NONE, &application.fingerprint_no_recurse,
	  "fingerprint: with --folder, ignore subdirectories", NULL },
	{ "seed", 0, 0, G_OPTION_ARG_INT64, &application.fingerprint_seed,
	  "fingerprint: hash seed for a single file (default 1)", "N" },
	{ "raw", 0, 0, G_OPTION_ARG_NONE, &application.fingerprint_raw,
	  "fingerprint: hash bytes verbatim, without stripping whitespace", NULL },

	{ "version", 0, 0, G_OPTION_ARG_NONE, &opt_version,
	  "Print the version and exit", NULL },
	{ "license", 0, 0, G_OPTION_ARG_NONE, &opt_license,
	  "Print licensing information and exit", NULL },
	/* No arg_description: the context's parameter string already shows the
	 * command and its arguments, and GLib would print it a second time. */
	{ G_OPTION_REMAINING, 0, 0, G_OPTION_ARG_STRING_ARRAY, &opt_remaining,
	  NULL, NULL },
	{ NULL, 0, 0, 0, NULL, NULL, NULL }
};

static gchar *
build_description(void)
{
	g_autofree gchar *config_path = wowam_config_default_path();
	g_autofree gchar *state_dir = wowam_state_directory();

	return g_strdup_printf(
		"Commands:\n"
		"  detect                     Report where a World of Warcraft install was found\n"
		"  flavors                    List the WoW flavors found in the install\n"
		"  search <query>             Search CurseForge addons for the active flavor\n"
		"  info <id|slug>             Show one project and its files for the flavor\n"
		"  install <id|slug>...       Install (or reinstall) addons\n"
		"  update [addon]...          Update managed addons; all of them if none named\n"
		"  outdated [addon]...        Report which managed addons have a newer file\n"
		"  list                       List addons %s manages for the flavor\n"
		"  remove <addon>...          Delete addon folders and forget them\n"
		"  adopt                      Fingerprint unmanaged folders and claim matches\n"
		"  backup [FILE]              Write a tar of the flavor's addons and state\n"
		"  restore FILE               Restore addons from a backup archive\n"
		"  sync --to DEST             Copy one flavor's addons to another machine\n"
		"  fingerprint <path>...      Print CurseForge fingerprints\n"
		"\n"
		"Environment:\n"
		"  WOWAM_API_KEY              CurseForge Core API key\n"
		"  WOWAM_HOST                 ssh destination holding the installation\n"
		"  WOWAM_WOW_PATH             World of Warcraft installation directory\n"
		"  WOWAM_API_BASE             Override the API base URL (testing only)\n"
		"  WOWAM_WEB_BASE             Override the website base URL (testing only)\n"
		"  WOWAM_ALLOW_WEB_DOWNLOAD   Same as --allow-web-download\n"
		"  WOWAM_SSH                  ssh program to use (testing only)\n"
		"\n"
		"Configuration (%s):\n"
		"  api_key: <key from %s>\n"
		"  host: mob-zach              # omit, or 'local', for this machine\n"
		"  wow_path: /games/World of Warcraft   # omit to auto-detect\n"
		"  flavor: retail\n"
		"\n"
		"With no wow_path, the Flatpak Steam, native Steam, Lutris and Wine layouts\n"
		"are searched for a directory holding _retail_ and friends; '%s detect'\n"
		"shows what that search finds.\n"
		"\n"
		"State is one YAML file per flavor under %s, in local/ for this\n"
		"machine and hosts/<host>/ for a remote one, so the same flavor on two\n"
		"machines never shares a file.\n"
		"\n"
		"Examples:\n"
		"  # Where is it, and which flavors are recognised\n"
		"  %s detect\n"
		"  %s flavors\n"
		"\n"
		"  # Find and install a boss mod on retail\n"
		"  %s --flavor retail search 'boss mods'\n"
		"  %s --flavor retail install deadly-boss-mods\n"
		"\n"
		"  # Take over the addons the CurseForge client already installed\n"
		"  %s --flavor retail --dry-run adopt\n"
		"  %s --flavor retail adopt\n"
		"\n"
		"  # See what is stale, then update everything\n"
		"  %s --flavor retail outdated\n"
		"  %s --flavor retail update\n"
		"\n"
		"  # Remove an addon without being asked twice\n"
		"  %s --flavor retail --yes remove details\n"
		"\n"
		"  # Rehearse a full update without writing anything\n"
		"  %s --flavor retail --dry-run update\n"
		"\n"
		"  # Everything above works against another machine over ssh\n"
		"  %s --host mob-zach detect\n"
		"  %s --host mob-zach --flavor retail adopt\n"
		"\n"
		"  # Back up a flavor, then put it back\n"
		"  %s backup\n"
		"  %s backup addons.tar.gz\n"
		"  %s restore addons.tar.gz\n"
		"\n"
		"  # Copy retail addons from the configured host to this machine\n"
		"  %s --flavor retail sync --to local\n"
		"  %s --flavor retail sync --from mob-zach --to other-box\n"
		"\n"
		"  # Fingerprint an installed addon the way CurseForge sees it\n"
		"  %s fingerprint --addon '_retail_/Interface/AddOns/DBM-Core'\n",
		WOWAM_PROGRAM_NAME, config_path, WOWAM_API_CONSOLE, WOWAM_PROGRAM_NAME,
		state_dir, WOWAM_PROGRAM_NAME, WOWAM_PROGRAM_NAME, WOWAM_PROGRAM_NAME,
		WOWAM_PROGRAM_NAME, WOWAM_PROGRAM_NAME, WOWAM_PROGRAM_NAME,
		WOWAM_PROGRAM_NAME, WOWAM_PROGRAM_NAME, WOWAM_PROGRAM_NAME,
		WOWAM_PROGRAM_NAME, WOWAM_PROGRAM_NAME, WOWAM_PROGRAM_NAME,
		WOWAM_PROGRAM_NAME, WOWAM_PROGRAM_NAME, WOWAM_PROGRAM_NAME,
		WOWAM_PROGRAM_NAME, WOWAM_PROGRAM_NAME, WOWAM_PROGRAM_NAME);
}

static void
print_license(void)
{
	g_print(
		"%s %s\n"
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
		"Austin Appleby, which its author placed in the public domain.\n"
		"\n"
		"%s is not affiliated with, endorsed by, or supported by Overwolf,\n"
		"CurseForge or Blizzard Entertainment.  Use your own CurseForge Core\n"
		"API key, obtained from %s.\n",
		WOWAM_PROGRAM_NAME, wowam_get_version_string(), WOWAM_PROGRAM_NAME,
		WOWAM_API_CONSOLE);
}

static const Command *
find_command(
    const gchar    *name
){
	gsize i;

	for (i = 0; NULL != commands[i].name; i++) {
		if (0 == g_strcmp0(commands[i].name, name)
		    || (NULL != commands[i].alias
		        && 0 == g_strcmp0(commands[i].alias, name))) {
			return &commands[i];
		}
	}

	return NULL;
}

int
main(
    int     argc,
    char  **argv
){
	g_autoptr(GOptionContext) context = NULL;
	g_autoptr(GError) error = NULL;
	g_autofree gchar *description = NULL;
	const Command *command;
	const gchar *empty[] = { NULL };
	const gchar * const *arguments;
	gint status;

	/* Adopt the user's locale so that character handling and the width
	 * calculations behind the aligned output see real UTF-8, then pin
	 * LC_NUMERIC back to C: a decimal comma in a download count would be
	 * wrong for anything parsing the piped output. */
	(void)setlocale(LC_ALL, "");

	/* Zero is a meaningful value for --parallel, so the struct's zeroed
	 * state cannot stand in for "not given". */
	application.opt_parallel = -1;
	(void)setlocale(LC_NUMERIC, "C");

	application.opt_page_size = DEFAULT_PAGE_SIZE;
	application.fingerprint_seed = WOWAM_FINGERPRINT_SEED;

	description = build_description();

	context = g_option_context_new(
		"COMMAND [ARGUMENTS] - manage World of Warcraft addons from CurseForge");
	g_option_context_set_description(context, description);
	g_option_context_add_main_entries(context, entries, NULL);

	if (!g_option_context_parse(context, &argc, &argv, &error)) {
		wowam_error("%s", error->message);
		return EXIT_USAGE;
	}

	if (opt_license) {
		print_license();
		return EXIT_OK;
	}

	if (opt_version) {
		g_print("%s %s\n", WOWAM_PROGRAM_NAME, wowam_get_version_string());
		return EXIT_OK;
	}

	if (NULL == opt_remaining || NULL == opt_remaining[0]) {
		g_autofree gchar *help = g_option_context_get_help(context, TRUE, NULL);

		g_printerr("%s", help);
		return EXIT_USAGE;
	}

	command = find_command(opt_remaining[0]);
	if (NULL == command) {
		wowam_error("unknown command '%s' (try --help)", opt_remaining[0]);
		return EXIT_USAGE;
	}

	if (application.opt_page_size <= 0) {
		wowam_error("--page-size needs a positive number");
		return EXIT_USAGE;
	}

	wowam_log_configure(application.quiet, application.verbose,
	                    application.assume_yes, application.dry_run);

	if (!wowam_app_init(&application, &error)) {
		wowam_error("%s", error->message);
		return EXIT_FAILED;
	}

	arguments = (NULL != opt_remaining[1])
		? (const gchar * const *)(opt_remaining + 1)
		: empty;

	status = command->run(&application, arguments, &error) ? EXIT_OK : EXIT_FAILED;

	if (EXIT_OK != status && NULL != error) {
		wowam_error("%s", error->message);
	}

	/* Always unwind: the work directory holds the ssh control socket, and a
	 * stray one makes the next run reuse a dead connection. */
	wowam_app_clear(&application);
	g_strfreev(opt_remaining);

	return status;
}
