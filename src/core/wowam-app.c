/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-app.c - run state shared by every command */

#include "wowam.h"

#include <gio/gio.h>
#include <glib/gstdio.h>

/* Resolution order for every setting: command line, environment, then the
 * configuration file.  Returns NULL when none of them has it. */
static const gchar *
resolve_setting(
    WowamApp       *app,
    const gchar    *option,
    const gchar    *variable,
    const gchar    *key
){
	const gchar *value;

	if (NULL != option && '\0' != option[0]) {
		return option;
	}

	if (NULL != variable) {
		value = g_getenv(variable);

		if (NULL != value && '\0' != value[0]) {
			return value;
		}
	}

	return wowam_config_get(app->config, key);
}

/* TRUE when @host names this machine.  Compared on the short name as well as
 * the whole one, so that "sd-zach", "sd-zach.lan" and a fully qualified
 * local hostname all recognise each other, and case insensitively because
 * DNS names are. */
static gboolean
host_is_this_machine(
    const gchar    *host
){
	g_autofree gchar *host_short = NULL;
	g_autofree gchar *local_short = NULL;
	const gchar *local;
	const gchar *dot;

	if (NULL == host || '\0' == host[0]) {
		return FALSE;
	}

	/* A destination carrying a user or a port is an explicit ssh request,
	 * not a plain hostname, and is left alone. */
	if (NULL != strchr(host, '@') || NULL != strchr(host, ':')) {
		return FALSE;
	}

	local = g_get_host_name();
	if (NULL == local || '\0' == local[0]) {
		return FALSE;
	}

	if (0 == g_ascii_strcasecmp(host, local)) {
		return TRUE;
	}

	dot = strchr(host, '.');
	host_short = (NULL != dot) ? g_strndup(host, (gsize)(dot - host))
	                           : g_strdup(host);

	dot = strchr(local, '.');
	local_short = (NULL != dot) ? g_strndup(local, (gsize)(dot - local))
	                            : g_strdup(local);

	return (0 == g_ascii_strcasecmp(host_short, local_short));
}

/* A setting scoped to the host being acted on, which beats the global one.
 * The configuration file nests these:
 *
 *   hosts:
 *     sd-zach:
 *       wow_path: /home/zach/Games/blizzard/World of Warcraft
 *
 * and wowam_config_load() flattens that to "hosts.sd-zach.wow_path".  Only
 * meaningful once a host is resolved, so callers pass it after
 * wowam_app_require_host(). */
static const gchar *
resolve_host_setting(
    WowamApp       *app,
    const gchar    *key
){
	g_autofree gchar *scoped = NULL;
	const gchar *value;

	if (NULL != app->host) {
		scoped = g_strconcat("hosts.", app->host, ".", key, NULL);
		return wowam_config_get(app->config, scoped);
	}

	/* Acting on this machine.  The configured name still selects its block,
	 * because a host that turned out to be this machine must keep the
	 * settings written for it - running wowam on sd-zach has to find
	 * hosts.sd-zach.wow_path, not fall back to a global path meant for some
	 * other machine. */
	if (NULL != app->host_alias) {
		g_autofree gchar *by_alias = NULL;

		by_alias = g_strconcat("hosts.", app->host_alias, ".", key, NULL);
		value = wowam_config_get(app->config, by_alias);

		if (NULL != value) {
			return value;
		}
	}

	/* A "local" block keeps the global keys free for settings that are not
	 * per machine at all, such as the API key. */
	scoped = g_strconcat("hosts.local.", key, NULL);
	return wowam_config_get(app->config, scoped);
}

/**
 * wowam_app_allow_web_download:
 * @app: the application
 *
 * Whether to fall back to the CurseForge website's download route for a file
 * the Core API will not serve.  A project's author can disable third party
 * API distribution, which makes both the file record's downloadUrl and the
 * /download-url endpoint refuse; the website still serves it, and that is
 * the route the official client uses.  Routing around the author's setting
 * is the user's decision, so it is off by default and never implied.
 *
 * Returns: %TRUE when the option, the environment variable or the
 *   configuration file enables it
 */
gboolean
wowam_app_allow_web_download(
    WowamApp   *app
){
	const gchar *value;

	g_return_val_if_fail(app != NULL, FALSE);

	if (app->opt_allow_web_download) {
		return TRUE;
	}

	value = resolve_setting(app, NULL, "WOWAM_ALLOW_WEB_DOWNLOAD",
	                        "allow_web_download");
	if (NULL == value) {
		return FALSE;
	}

	return (0 == g_ascii_strcasecmp(value, "true")
	        || 0 == g_ascii_strcasecmp(value, "yes")
	        || 0 == g_strcmp0(value, "1"));
}

/**
 * wowam_app_parallel:
 * @app: the application
 *
 * How many archives to fetch at once.  0 and 1 both mean "one at a time",
 * which skips the concurrent path entirely rather than running it with a
 * limit of one.
 *
 * Returns: the concurrency limit, at least 1 and at most
 *   %WOWAM_PARALLEL_MAX
 */
guint
wowam_app_parallel(
    WowamApp   *app
){
	const gchar *value;
	gint64 parsed;

	g_return_val_if_fail(app != NULL, WOWAM_PARALLEL_DEFAULT);

	/* Negative is rejected by the option parser's own range check below;
	 * -1 is the sentinel for "not given". */
	if (app->opt_parallel >= 0) {
		parsed = app->opt_parallel;
	} else {
		value = resolve_host_setting(app, "parallel");
		if (NULL == value) {
			value = resolve_setting(app, NULL, "WOWAM_PARALLEL", "parallel");
		}

		if (NULL == value || '\0' == value[0]) {
			return WOWAM_PARALLEL_DEFAULT;
		}

		{
			gchar *end = NULL;

			parsed = g_ascii_strtoll(value, &end, 10);
			if (NULL == end || '\0' != *end) {
				wowam_warn("ignoring parallel=%s: not a number", value);
				return WOWAM_PARALLEL_DEFAULT;
			}
		}
	}

	if (parsed <= 1) {
		return 1;
	}

	if (parsed > WOWAM_PARALLEL_MAX) {
		wowam_warn("clamping --parallel %" G_GINT64_FORMAT " to %d",
		           parsed, WOWAM_PARALLEL_MAX);
		return WOWAM_PARALLEL_MAX;
	}

	return (guint)parsed;
}

/**
 * wowam_app_web_base:
 * @app: the application
 *
 * Returns: (transfer none): the base URL for the website download route
 */
const gchar *
wowam_app_web_base(
    WowamApp   *app
){
	const gchar *base;

	g_return_val_if_fail(app != NULL, WOWAM_WEB_DEFAULT_BASE);

	/* Mirrors WOWAM_API_BASE: the test suite needs this route to reach the
	 * mock rather than curseforge.com. */
	base = g_getenv("WOWAM_WEB_BASE");
	if (NULL != base && '\0' != base[0]) {
		return base;
	}

	return WOWAM_WEB_DEFAULT_BASE;
}

gboolean
wowam_app_init(
    WowamApp   *app,
    GError    **error
){
	g_autofree gchar *config_path = NULL;

	g_return_val_if_fail(app != NULL, FALSE);

	config_path = wowam_config_default_path();
	app->config = wowam_config_load(config_path, error);
	if (NULL == app->config) {
		return FALSE;
	}

	app->work_dir = g_dir_make_tmp(WOWAM_PROGRAM_NAME ".XXXXXX", error);
	if (NULL == app->work_dir) {
		return FALSE;
	}

	return TRUE;
}

void
wowam_app_clear(
    WowamApp   *app
){
	if (NULL == app) {
		return;
	}

	/* The ssh connection has to close before the work directory holding its
	 * control socket goes away. */
	g_clear_pointer(&app->fs, wowam_fs_free);
	g_clear_pointer(&app->api, wowam_api_free);
	g_clear_pointer(&app->state, wowam_state_free);
	g_clear_pointer(&app->flavor, wowam_flavor_free);
	g_clear_pointer(&app->config, wowam_config_free);

	if (NULL != app->work_dir) {
		g_autoptr(GFile) directory = g_file_new_for_path(app->work_dir);

		(void)g_file_trash(directory, NULL, NULL);

		/* Trash is a courtesy; a scratch directory must not survive. */
		if (g_file_test(app->work_dir, G_FILE_TEST_EXISTS)) {
			const gchar *argv[] = { "rm", "-rf", "--", NULL, NULL };

			argv[3] = app->work_dir;
			(void)g_spawn_sync(NULL, (gchar **)argv, NULL,
			                   G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL
			                   | G_SPAWN_STDERR_TO_DEV_NULL,
			                   NULL, NULL, NULL, NULL, NULL, NULL);
		}
	}

	g_clear_pointer(&app->work_dir, g_free);
	g_clear_pointer(&app->opt_host, g_free);
	g_clear_pointer(&app->opt_wow_path, g_free);
	g_clear_pointer(&app->opt_flavor, g_free);
	g_clear_pointer(&app->opt_from, g_free);
	g_clear_pointer(&app->opt_to, g_free);
	g_clear_pointer(&app->opt_from_path, g_free);
	g_clear_pointer(&app->opt_to_path, g_free);
	g_clear_pointer(&app->fingerprint_extensions, g_free);
	g_clear_pointer(&app->host, g_free);
	g_clear_pointer(&app->host_alias, g_free);
	g_clear_pointer(&app->wow_path, g_free);
	g_clear_pointer(&app->addons_dir, g_free);
	g_clear_pointer(&app->state_path, g_free);
}

gboolean
wowam_app_require_fs(
    WowamApp   *app,
    GError    **error
){
	const gchar *host;

	g_return_val_if_fail(app != NULL, FALSE);

	if (NULL != app->fs) {
		return TRUE;
	}

	host = resolve_setting(app, app->opt_host, "WOWAM_HOST", "host");

	/* "local" is how a command line overrides a host in the configuration
	 * file and gets back to this machine. */
	if (NULL != host && (0 == g_strcmp0(host, "local"))) {
		host = NULL;
	}

	if (NULL != host && '\0' != host[0]) {
		/* A configuration file is shared between machines, so the host it
		 * names is this machine about half the time.  Going out through ssh
		 * to reach our own filesystem would work, but it needs a key and a
		 * listening sshd for no benefit, so it is treated as local.  The
		 * name is kept as an alias: it still selects this machine's block
		 * in the configuration file. */
		if (host_is_this_machine(host)) {
			app->host_alias = g_strdup(host);
			wowam_debug("%s is this machine; working locally", host);
			host = NULL;
		} else {
			app->host = g_strdup(host);
			wowam_debug("operating on %s over ssh", app->host);
		}
	}

	app->fs = wowam_fs_new(app->host, app->work_dir, error);
	return NULL != app->fs;
}

gboolean
wowam_app_require_api(
    WowamApp   *app,
    GError    **error
){
	const gchar *key;
	const gchar *base;

	g_return_val_if_fail(app != NULL, FALSE);

	if (NULL != app->api) {
		return TRUE;
	}

	key = resolve_setting(app, NULL, "WOWAM_API_KEY", "api_key");
	if (NULL == key || '\0' == key[0]) {
		g_autofree gchar *config_path = wowam_config_default_path();

		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NO_API_KEY,
		            "no CurseForge API key.  Get a free one at %s then either\n"
		            "  export WOWAM_API_KEY=...\n"
		            "or put 'api_key: ...' in %s",
		            WOWAM_API_CONSOLE, config_path);
		return FALSE;
	}

	/* WOWAM_API_BASE exists so the test suite can point wowam at a mock
	 * server; it is not a documented knob for normal use. */
	base = g_getenv("WOWAM_API_BASE");
	app->api = wowam_api_new(base, key);
	return TRUE;
}

gboolean
wowam_app_require_wow_path(
    WowamApp   *app,
    GError    **error
){
	const gchar *configured;

	g_return_val_if_fail(app != NULL, FALSE);

	if (NULL != app->wow_path) {
		return TRUE;
	}

	if (!wowam_app_require_fs(app, error)) {
		return FALSE;
	}

	configured = resolve_setting(app, app->opt_wow_path, "WOWAM_WOW_PATH",
	                             "wow_path");

	/* A path under hosts.<host> wins over the global wow_path, because the
	 * global one can only ever be right for one machine.  The option and
	 * the environment variable still come first. */
	if ((NULL == app->opt_wow_path || '\0' == app->opt_wow_path[0])
	    && NULL == g_getenv("WOWAM_WOW_PATH")) {
		const gchar *scoped = resolve_host_setting(app, "wow_path");

		if (NULL != scoped && '\0' != scoped[0]) {
			configured = scoped;
		}
	}

	if (NULL != configured && '\0' != configured[0]) {
		app->wow_path = g_strdup(configured);
	} else {
		g_autoptr(GPtrArray) found = NULL;

		/* Nothing configured: go looking.  One hit is used silently,
		 * because naming the Proton prefix by hand every time is the whole
		 * reason this exists. */
		found = wowam_fs_discover_installations(app->fs, error);
		if (NULL == found) {
			return FALSE;
		}

		if (1 == found->len) {
			app->wow_path = g_strdup(g_ptr_array_index(found, 0));
			wowam_debug("discovered %s", app->wow_path);
		} else if (found->len > 1) {
			guint i;

			g_printerr("several installations found%s%s:\n",
			           (NULL != app->host) ? " on " : "",
			           (NULL != app->host) ? app->host : "");

			for (i = 0; i < found->len; i++) {
				g_printerr("  %s\n", (const gchar *)g_ptr_array_index(found, i));
			}

			g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_AMBIGUOUS,
			            "pick one with --wow-path");
			return FALSE;
		}
	}

	if (NULL == app->wow_path) {
		g_autofree gchar *config_path = wowam_config_default_path();

		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "no World of Warcraft directory%s%s, and none found in the usual places.\n"
		            "Run '%s%s%s detect' to see where it looked, then pass --wow-path,\n"
		            "export WOWAM_WOW_PATH, or put 'wow_path: ...' in %s",
		            (NULL != app->host) ? " on " : "",
		            (NULL != app->host) ? app->host : "",
		            WOWAM_PROGRAM_NAME,
		            (NULL != app->host) ? " --host " : "",
		            (NULL != app->host) ? app->host : "",
		            config_path);
		return FALSE;
	}

	/* Strip a trailing slash so later comparisons stay predictable. */
	{
		gsize length = strlen(app->wow_path);

		while (length > 1 && '/' == app->wow_path[length - 1]) {
			app->wow_path[length - 1] = '\0';
			length--;
		}
	}

	if (!wowam_fs_is_dir(app->fs, app->wow_path)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "not a directory%s%s: %s",
		            (NULL != app->host) ? " on " : "",
		            (NULL != app->host) ? app->host : "",
		            app->wow_path);
		return FALSE;
	}

	return TRUE;
}

gboolean
wowam_app_require_flavor(
    WowamApp   *app,
    GError    **error
){
	const gchar *requested;

	g_return_val_if_fail(app != NULL, FALSE);

	if (NULL != app->flavor) {
		return TRUE;
	}

	if (!wowam_app_require_wow_path(app, error)) {
		return FALSE;
	}

	requested = resolve_setting(app, app->opt_flavor, NULL, "flavor");

	app->flavor = wowam_flavor_resolve(app->fs, app->wow_path, requested, error);
	if (NULL == app->flavor) {
		return FALSE;
	}

	app->type_id = (app->opt_type_id > 0)
		? app->opt_type_id
		: app->flavor->type_id;

	if (app->type_id <= 0) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "no gameVersionTypeId known for flavor '%s'; pass --type-id",
		            app->flavor->key);
		return FALSE;
	}

	app->addons_dir = g_build_filename(app->wow_path, app->flavor->directory,
	                                   "Interface", "AddOns", NULL);
	/* Scoped by the configured name even when that name turned out to be
	 * this machine, so one installation keeps one state file.  Managing
	 * mob-zach over ssh and running on mob-zach directly describe the same
	 * AddOns directory, and giving them separate files would let the two
	 * views of it drift apart. */
	app->state_path = wowam_state_path_for(
		(NULL != app->host) ? app->host : app->host_alias,
		app->flavor->directory);

	if (app->flavor->ambiguous && app->opt_type_id <= 0) {
		wowam_debug("%s is reused across Classic expansions; assuming %s (%d). "
		            "Override with --type-id.",
		            app->flavor->directory, app->flavor->key, app->type_id);
	}

	wowam_debug("flavor %s dir %s product %s typeId %d",
	            app->flavor->key, app->flavor->directory,
	            (NULL != app->flavor->product) ? app->flavor->product : "none",
	            app->type_id);
	wowam_debug("addons %s", app->addons_dir);
	wowam_debug("state %s", app->state_path);

	return TRUE;
}

gboolean
wowam_app_require_state(
    WowamApp   *app,
    GError    **error
){
	g_return_val_if_fail(app != NULL, FALSE);

	if (NULL != app->state) {
		return TRUE;
	}

	if (!wowam_app_require_flavor(app, error)) {
		return FALSE;
	}

	app->state = wowam_state_load(app->state_path, error);
	if (NULL == app->state) {
		return FALSE;
	}

	wowam_state_set_metadata(app->state, app->flavor->key,
	                         app->flavor->directory, app->type_id,
	                         app->host, app->wow_path);
	return TRUE;
}

gboolean
wowam_app_require_addons_dir(
    WowamApp   *app,
    GError    **error
){
	g_return_val_if_fail(app != NULL, FALSE);

	if (wowam_fs_is_dir(app->fs, app->addons_dir)) {
		return TRUE;
	}

	if (app->dry_run) {
		return TRUE;
	}

	return wowam_fs_make_directory(app->fs, app->addons_dir, error);
}

gboolean
wowam_app_save_state(
    WowamApp   *app,
    GError    **error
){
	g_return_val_if_fail(app != NULL, FALSE);

	if (app->dry_run || NULL == app->state) {
		return TRUE;
	}

	return wowam_state_save(app->state, error);
}

const gchar *
wowam_app_host_label(
    WowamApp   *app
){
	g_return_val_if_fail(app != NULL, "local");

	return (NULL != app->host) ? app->host : "local";
}

/* --------------------------------------------------------------------------
 * A second installation
 * -------------------------------------------------------------------------- */

/* Finds the installation directory on @fs, searching the usual layouts when
 * @configured is NULL.  Shared by the run's own resolution and by
 * wowam_side_open(), so the two cannot drift apart. */
static gchar *
find_installation(
    WowamFs        *fs,
    const gchar    *host,
    const gchar    *configured,
    GError        **error
){
	g_autoptr(GPtrArray) found = NULL;
	g_autofree gchar *resolved = NULL;
	gsize length;

	if (NULL != configured && '\0' != configured[0]) {
		resolved = g_strdup(configured);
	} else {
		found = wowam_fs_discover_installations(fs, error);
		if (NULL == found) {
			return NULL;
		}

		if (1 == found->len) {
			resolved = g_strdup(g_ptr_array_index(found, 0));
		} else if (found->len > 1) {
			guint i;

			g_printerr("several installations found%s%s:\n",
			           (NULL != host) ? " on " : "",
			           (NULL != host) ? host : "");

			for (i = 0; i < found->len; i++) {
				g_printerr("  %s\n",
				           (const gchar *)g_ptr_array_index(found, i));
			}

			g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_AMBIGUOUS,
			            "pick one with --wow-path");
			return NULL;
		}
	}

	if (NULL == resolved) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "no World of Warcraft directory%s%s, and none found in "
		            "the usual places", (NULL != host) ? " on " : "",
		            (NULL != host) ? host : "");
		return NULL;
	}

	/* Strip a trailing slash so later comparisons stay predictable. */
	length = strlen(resolved);
	while (length > 1 && '/' == resolved[length - 1]) {
		resolved[length - 1] = '\0';
		length--;
	}

	if (!wowam_fs_is_dir(fs, resolved)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "not a directory%s%s: %s", (NULL != host) ? " on " : "",
		            (NULL != host) ? host : "", resolved);
		return NULL;
	}

	return g_steal_pointer(&resolved);
}

WowamSide *
wowam_side_open(
    WowamApp       *app,
    const gchar    *host,
    const gchar    *wow_path,
    const gchar    *flavor,
    GError        **error
){
	g_autoptr(WowamSide) side = NULL;

	g_return_val_if_fail(app != NULL, NULL);

	side = g_new0(WowamSide, 1);

	/* "local" is how a command line names this machine explicitly. */
	if (NULL != host && '\0' != host[0] && 0 != g_strcmp0(host, "local")) {
		side->host = g_strdup(host);
	}

	side->fs = wowam_fs_new(side->host, app->work_dir, error);
	if (NULL == side->fs) {
		return NULL;
	}

	side->wow_path = find_installation(side->fs, side->host, wow_path, error);
	if (NULL == side->wow_path) {
		return NULL;
	}

	side->flavor = wowam_flavor_resolve(side->fs, side->wow_path, flavor, error);
	if (NULL == side->flavor) {
		return NULL;
	}

	side->type_id = (app->opt_type_id > 0)
		? app->opt_type_id
		: side->flavor->type_id;

	if (side->type_id <= 0) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "no gameVersionTypeId known for flavor '%s'; pass --type-id",
		            side->flavor->key);
		return NULL;
	}

	side->addons_dir = g_build_filename(side->wow_path, side->flavor->directory,
	                                    "Interface", "AddOns", NULL);
	side->state_path = wowam_state_path_for(side->host, side->flavor->directory);

	wowam_debug("side %s: %s (%s)", wowam_side_host_label(side),
	            side->addons_dir, side->flavor->key);
	return g_steal_pointer(&side);
}

void
wowam_side_free(
    WowamSide  *side
){
	if (NULL == side) {
		return;
	}

	g_clear_pointer(&side->fs, wowam_fs_free);
	g_clear_pointer(&side->flavor, wowam_flavor_free);
	g_free(side->host);
	g_free(side->wow_path);
	g_free(side->addons_dir);
	g_free(side->state_path);
	g_free(side);
}

const gchar *
wowam_side_host_label(
    WowamSide  *side
){
	g_return_val_if_fail(side != NULL, "local");

	return (NULL != side->host) ? side->host : "local";
}
