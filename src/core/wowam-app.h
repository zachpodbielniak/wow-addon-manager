/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-app.h - run state shared by every command */

#ifndef WOWAM_APP_H
#define WOWAM_APP_H

#if !defined(WOWAM_INSIDE) && !defined(WOWAM_COMPILATION)
#error "Only <wowam.h> can be included directly."
#endif

#include <glib.h>

#include "wowam-types.h"
#include "core/wowam-api.h"
#include "core/wowam-flavor.h"
#include "core/wowam-fs.h"
#include "core/wowam-state.h"

G_BEGIN_DECLS

/* Archives fetched at once when nothing says otherwise.  Four is enough to
 * keep a connection busy through a CDN's per-connection throughput without
 * looking like a scraper to CurseForge. */
#define WOWAM_PARALLEL_DEFAULT  (4)

/* An upper bound, so a typo cannot open hundreds of connections. */
#define WOWAM_PARALLEL_MAX      (16)

struct _WowamApp {
	/* As given on the command line.  Empty strings mean "not given", so
	 * that an option can override a configuration file entry. */
	gchar      *opt_host;
	gchar      *opt_wow_path;
	gchar      *opt_flavor;
	gchar      *opt_from;       /* sync source */
	gchar      *opt_to;         /* sync destination */
	gchar      *opt_from_path;  /* sync source installation */
	gchar      *opt_to_path;    /* sync destination installation */
	gint        opt_type_id;
	gint        opt_page_size;
	/* -1 means "not given"; 0 and 1 both mean sequential. */
	gint        opt_parallel;
	gboolean    dry_run;
	gboolean    assume_yes;
	/* Opt in to fetching a file the Core API refuses to serve; see
	 * wowam_app_allow_web_download(). */
	gboolean    opt_allow_web_download;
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
	/* The configured name when it turned out to be this machine, so its
	 * hosts.<name> block still applies; NULL otherwise. */
	gchar       *host_alias;
	gchar       *wow_path;
	WowamFlavor *flavor;
	gint         type_id;
	gchar       *addons_dir;
	gchar       *state_path;
	WowamFs     *fs;
	WowamApi    *api;
	WowamState  *state;
};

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
/* TRUE when the user has opted in to downloading a file through the
 * CurseForge website route, for a project whose author disabled third party
 * API distribution.  Settable with --allow-web-download, the environment
 * variable WOWAM_ALLOW_WEB_DOWNLOAD, or allow_web_download in the config. */
gboolean
wowam_app_allow_web_download(
    WowamApp   *app
);

/* The website base used for that route.  WOWAM_WEB_BASE overrides it so the
 * test suite can point it at the mock; otherwise it is curseforge.com. */
const gchar *
wowam_app_web_base(
    WowamApp   *app
);

/* How many archives to download at once; 1 means one at a time.  Settable
 * with --parallel, WOWAM_PARALLEL, parallel in the config, or parallel under
 * hosts.<host> in the config. */
guint
wowam_app_parallel(
    WowamApp   *app
);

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

/* --------------------------------------------------------------------------
 * A second installation
 * -------------------------------------------------------------------------- */

/* One resolved installation, independent of the run's configured host, for
 * commands that span two machines.  WowamApp resolves exactly one; sync needs
 * both ends, so it opens these instead. */
typedef struct {
	WowamFs     *fs;
	gchar       *host;          /* NULL for this machine */
	gchar       *wow_path;
	WowamFlavor *flavor;
	gint         type_id;
	gchar       *addons_dir;
	gchar       *state_path;
} WowamSide;

/* Opens @host, finds its installation and resolves @flavor on it.  @host may
 * be NULL or "local" for this machine.  @wow_path may be NULL to search the
 * usual layouts. */
WowamSide *
wowam_side_open(
    WowamApp       *app,
    const gchar    *host,
    const gchar    *wow_path,
    const gchar    *flavor,
    GError        **error
);

void
wowam_side_free(
    WowamSide  *side
);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(WowamSide, wowam_side_free)

const gchar *
wowam_side_host_label(
    WowamSide  *side
);

/* "mob-zach" or "local", for messages. */
const gchar *
wowam_app_host_label(
    WowamApp   *app
);

G_END_DECLS

#endif /* WOWAM_APP_H */
