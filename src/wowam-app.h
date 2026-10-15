/* wowam-app.h - run state shared by every command.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */

#ifndef WOWAM_APP_H
#define WOWAM_APP_H

#include "wowam-api.h"
#include "wowam-flavor.h"
#include "wowam-fs.h"
#include "wowam-state.h"

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
	/* As given on the command line.  Empty strings mean "not given", so
	 * that an option can override a configuration file entry. */
	gchar      *opt_host;
	gchar      *opt_wow_path;
	gchar      *opt_flavor;
	gint        opt_type_id;
	gint        opt_page_size;
	gboolean    dry_run;
	gboolean    assume_yes;
	gboolean    quiet;
	gboolean    verbose;

	/* Fingerprint options, for the fingerprint command. */
	gboolean    fingerprint_addon;
	gboolean    fingerprint_folder;
	gboolean    fingerprint_raw;
	gboolean    fingerprint_no_recurse;
	gchar      *fingerprint_extensions;
	gint64      fingerprint_seed;

	/* Resolved lazily, in dependency order. */
	WowamConfig *config;
	gchar       *work_dir;
	gchar       *host;          /* NULL for this machine */
	gchar       *wow_path;
	WowamFlavor *flavor;
	gint         type_id;
	gchar       *addons_dir;
	gchar       *state_path;
	WowamFs     *fs;
	WowamApi    *api;
	WowamState  *state;
} WowamApp;

gboolean
wowam_app_init(
    WowamApp   *app,
    GError    **error
);

void
wowam_app_clear(
    WowamApp   *app
);

/* Works out which machine holds the installation and opens access to it.
 * Everything downstream depends on this, so it runs first. */
gboolean
wowam_app_require_fs(
    WowamApp   *app,
    GError    **error
);

/* Opens an API session, failing with a message that says where to get a key
 * when none is configured. */
gboolean
wowam_app_require_api(
    WowamApp   *app,
    GError    **error
);

/* Finds the installation directory, searching the usual layouts when none is
 * configured. */
gboolean
wowam_app_require_wow_path(
    WowamApp   *app,
    GError    **error
);

/* Picks the flavor and fills in everything that depends on it: the
 * gameVersionTypeId, the AddOns directory and the state file path. */
gboolean
wowam_app_require_flavor(
    WowamApp   *app,
    GError    **error
);

/* Loads the state file for the resolved flavor, or an empty one. */
gboolean
wowam_app_require_state(
    WowamApp   *app,
    GError    **error
);

/* Creates the AddOns directory unless this is a dry run. */
gboolean
wowam_app_require_addons_dir(
    WowamApp   *app,
    GError    **error
);

/* Writes the state file, unless this is a dry run. */
gboolean
wowam_app_save_state(
    WowamApp   *app,
    GError    **error
);

/* "mob-zach" or "local", for messages. */
const gchar *
wowam_app_host_label(
    WowamApp   *app
);

G_END_DECLS

#endif /* WOWAM_APP_H */
