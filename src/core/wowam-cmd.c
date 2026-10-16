/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-cmd.c - the commands */

#include "wowam.h"

#include <gio/gio.h>

#include <string.h>

/* Width the info command aligns its field names to. */
#define FIELD_WIDTH     (9)

/* Hash algorithm ids in a file record's hashes[] array. */
#define HASH_ALGO_SHA1  (1)
#define HASH_ALGO_MD5   (2)

/* --------------------------------------------------------------------------
 * Shared helpers
 * -------------------------------------------------------------------------- */

static gboolean
is_all_digits(
    const gchar    *text
){
	gsize i;

	if (NULL == text || '\0' == text[0]) {
		return FALSE;
	}

	for (i = 0; '\0' != text[i]; i++) {
		if (!g_ascii_isdigit(text[i])) {
			return FALSE;
		}
	}

	return TRUE;
}

/* Turns a user-supplied addon reference into a CurseForge project id.
 * Accepts a numeric id, a slug, or the key of a managed addon. */
static gboolean
resolve_mod_id(
    WowamApp       *app,
    const gchar    *reference,
    gint64         *out_mod_id,
    GError        **error
){
	g_autoptr(JsonNode) response = NULL;
	JsonArray *data;
	JsonObject *first;

	if (is_all_digits(reference)) {
		*out_mod_id = g_ascii_strtoll(reference, NULL, 10);
		return TRUE;
	}

	if (NULL != app->state) {
		const WowamAddon *addon = wowam_state_lookup(app->state, reference);

		if (NULL != addon && addon->mod_id > 0) {
			*out_mod_id = addon->mod_id;
			return TRUE;
		}
	}

	/* The search endpoint accepts an exact slug, which is how the client
	 * turns a curseforge.com URL into a project id. */
	{
		g_autoptr(GPtrArray) full = g_ptr_array_new_with_free_func(g_free);

		g_ptr_array_add(full, g_strdup("gameId"));
		g_ptr_array_add(full, g_strdup_printf("%d", WOWAM_WOW_GAME_ID));
		g_ptr_array_add(full, g_strdup("classId"));
		g_ptr_array_add(full, g_strdup_printf("%d", WOWAM_WOW_CLASS_ID));
		g_ptr_array_add(full, g_strdup("pageSize"));
		g_ptr_array_add(full, g_strdup("1"));
		g_ptr_array_add(full, g_strdup("slug"));
		g_ptr_array_add(full, g_strdup(reference));
		g_ptr_array_add(full, NULL);

		response = wowam_api_get(app->api, "v1/mods/search",
		                         (const gchar * const *)full->pdata, error);
	}

	if (NULL == response) {
		return FALSE;
	}

	data = wowam_json_data_array(response);
	if (NULL == data || 0 == json_array_get_length(data)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "no addon found for '%s' "
		            "(try a numeric project id or the curseforge.com slug)",
		            reference);
		return FALSE;
	}

	first = json_array_get_object_element(data, 0);
	*out_mod_id = wowam_json_int(first, "id");
	return TRUE;
}

/* Fetches one project record. */
static JsonNode *
fetch_mod(
    WowamApp   *app,
    gint64      mod_id,
    GError    **error
){
	g_autofree gchar *path = NULL;

	path = g_strdup_printf("v1/mods/%" G_GINT64_FORMAT, mod_id);
	return wowam_api_get(app->api, path, NULL, error);
}

/* Fetches one file record. */
static JsonNode *
fetch_file(
    WowamApp   *app,
    gint64      mod_id,
    gint64      file_id,
    GError    **error
){
	g_autofree gchar *path = NULL;

	path = g_strdup_printf("v1/mods/%" G_GINT64_FORMAT "/files/%" G_GINT64_FORMAT,
	                       mod_id, file_id);
	return wowam_api_get(app->api, path, NULL, error);
}

/* The newest file id for a project that targets the active flavor.
 * latestFilesIndexes carries one entry per game version, which is the
 * per-flavor index the client itself uses; file ids increase monotonically,
 * so the highest id in the flavor is its newest file.  Yields 0 when the
 * project publishes nothing for this flavor. */
static gboolean
latest_file_id(
    WowamApp   *app,
    gint64      mod_id,
    gint64     *out_file_id,
    GError    **error
){
	g_autoptr(JsonNode) response = NULL;
	JsonObject *data;
	JsonArray *indexes;
	gint64 best = 0;
	guint i;

	response = fetch_mod(app, mod_id, error);
	if (NULL == response) {
		return FALSE;
	}

	data = wowam_json_data_object(response);
	indexes = wowam_json_array(data, "latestFilesIndexes");

	for (i = 0; NULL != indexes && i < json_array_get_length(indexes); i++) {
		JsonObject *entry = json_array_get_object_element(indexes, i);
		gint64 file_id;

		if (app->type_id != (gint)wowam_json_int(entry, "gameVersionTypeId")) {
			continue;
		}

		file_id = wowam_json_int(entry, "fileId");
		if (file_id > best) {
			best = file_id;
		}
	}

	if (best > 0) {
		*out_file_id = best;
		return TRUE;
	}

	/* Fall back to the paged file list: some projects publish files that are
	 * not represented in latestFilesIndexes. */
	{
		g_autoptr(JsonNode) files = NULL;
		g_autofree gchar *path = NULL;
		g_autofree gchar *type_id = NULL;
		const gchar *query[5];
		JsonArray *list;

		path = g_strdup_printf("v1/mods/%" G_GINT64_FORMAT "/files", mod_id);
		type_id = g_strdup_printf("%d", app->type_id);
		query[0] = "gameVersionTypeId";
		query[1] = type_id;
		query[2] = "pageSize";
		query[3] = "50";
		query[4] = NULL;

		files = wowam_api_get(app->api, path, query, error);
		if (NULL == files) {
			return FALSE;
		}

		list = wowam_json_data_array(files);
		for (i = 0; NULL != list && i < json_array_get_length(list); i++) {
			JsonObject *entry = json_array_get_object_element(list, i);
			gint64 file_id = wowam_json_int(entry, "id");

			if (file_id > best) {
				best = file_id;
			}
		}
	}

	*out_file_id = best;
	return TRUE;
}

/* A download URL for a file, asking the dedicated endpoint when the file
 * record omits one, which happens for a project that opted out of third
 * party distribution. */
static gchar *
resolve_download_url(
    WowamApp       *app,
    JsonObject     *file,
    gint64          mod_id,
    gint64          file_id,
    GError        **error
){
	g_autoptr(JsonNode) response = NULL;
	g_autofree gchar *path = NULL;
	const gchar *url;
	JsonNode *data;

	url = wowam_json_string(file, "downloadUrl");
	if (NULL != url && '\0' != url[0]) {
		return g_strdup(url);
	}

	wowam_debug("file %" G_GINT64_FORMAT " has no downloadUrl; asking /download-url",
	            file_id);

	path = g_strdup_printf("v1/mods/%" G_GINT64_FORMAT "/files/%" G_GINT64_FORMAT
	                       "/download-url", mod_id, file_id);
	response = wowam_api_get(app->api, path, NULL, error);
	if (NULL == response) {
		return NULL;
	}

	data = JSON_NODE_HOLDS_OBJECT(response)
		? json_object_get_member(json_node_get_object(response), "data")
		: NULL;

	if (NULL != data && JSON_NODE_HOLDS_VALUE(data)
	    && G_TYPE_STRING == json_node_get_value_type(data)) {
		const gchar *resolved = json_node_get_string(data);

		if (NULL != resolved && '\0' != resolved[0]) {
			return g_strdup(resolved);
		}
	}

	g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_DISTRIBUTABLE,
	            "project %" G_GINT64_FORMAT " does not allow API downloads of "
	            "file %" G_GINT64_FORMAT ";\n"
	            "install it manually from https://www.curseforge.com/wow/addons",
	            mod_id, file_id);
	return NULL;
}

/* Verifies a downloaded archive against whichever hash the API supplied. */
static gboolean
verify_download(
    JsonObject     *file,
    const gchar    *archive,
    GError        **error
){
	JsonArray *hashes;
	guint i;

	hashes = wowam_json_array(file, "hashes");

	for (i = 0; NULL != hashes && i < json_array_get_length(hashes); i++) {
		JsonObject *entry = json_array_get_object_element(hashes, i);
		const gchar *expected = wowam_json_string(entry, "value");
		gint algo = (gint)wowam_json_int(entry, "algo");
		g_autofree gchar *contents = NULL;
		g_autofree gchar *actual = NULL;
		GChecksumType type;
		gsize length;

		if (NULL == expected || '\0' == expected[0]) {
			continue;
		}

		if (HASH_ALGO_SHA1 == algo) {
			type = G_CHECKSUM_SHA1;
		} else if (HASH_ALGO_MD5 == algo) {
			type = G_CHECKSUM_MD5;
		} else {
			continue;
		}

		if (!g_file_get_contents(archive, &contents, &length, error)) {
			return FALSE;
		}

		actual = g_compute_checksum_for_data(type, (const guchar *)contents, length);

		if (0 != g_ascii_strcasecmp(actual, expected)) {
			g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_CHECKSUM,
			            "checksum mismatch for %s: expected %s, got %s",
			            archive, expected, actual);
			return FALSE;
		}

		wowam_debug("checksum ok (algo %d)", algo);
		return TRUE;
	}

	wowam_warn("file record carried no checksum; skipping verification");
	return TRUE;
}

/* Deletes one addon folder.  Refuses anything that is not a plain name
 * directly under AddOns: a wrong path under Interface/ is not cheap to
 * recover, and addons are cheap to redownload. */
static gboolean
remove_addon_folder(
    WowamApp       *app,
    const gchar    *folder,
    GError        **error
){
	g_autofree gchar *target = NULL;

	if (NULL == folder || '\0' == folder[0]
	    || 0 == g_strcmp0(folder, ".")
	    || NULL != strchr(folder, '/')
	    || NULL != strstr(folder, "..")) {
		wowam_warn("refusing to delete suspicious folder name '%s'",
		           (NULL != folder) ? folder : "");
		return TRUE;
	}

	target = g_build_filename(app->addons_dir, folder, NULL);

	if (!wowam_fs_exists(app->fs, target)) {
		wowam_debug("already gone: %s", target);
		return TRUE;
	}

	if (app->dry_run) {
		g_autofree gchar *pretty = wowam_format_path(target);

		wowam_print_line(WOWAM_STYLE_DIM, "  would delete %s", pretty);
		return TRUE;
	}

	return wowam_fs_remove_tree(app->fs, target, error);
}

/* Joins strings with a space, for one-line reporting. */
static gchar *
join_strings(
    GPtrArray      *strings
){
	g_autoptr(GString) out = NULL;
	guint i;

	out = g_string_new(NULL);
	for (i = 0; i < strings->len; i++) {
		if (i > 0) {
			g_string_append_c(out, ' ');
		}

		g_string_append(out, (const gchar *)g_ptr_array_index(strings, i));
	}

	return g_strdup(out->str);
}

/* Downloads and extracts one file, replacing whatever folders the state
 * previously attributed to this addon. */
static gboolean
install_file(
    WowamApp       *app,
    const gchar    *key,
    gint64          mod_id,
    gint64          file_id,
    const gchar    *mod_name,
    const gchar    *mod_slug,
    GError        **error
){
	g_autoptr(JsonNode) response = NULL;
	g_autofree gchar *download_url = NULL;
	g_autofree gchar *archive = NULL;
	g_autofree gchar *base = NULL;
	g_autoptr(WowamZip) zip = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	g_autofree gchar *joined = NULL;
	WowamAddon *addon;
	JsonObject *file;
	const gchar *file_name;
	const gchar *display_name;

	response = fetch_file(app, mod_id, file_id, error);
	if (NULL == response) {
		return FALSE;
	}

	file = wowam_json_data_object(response);
	if (NULL == file) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_API_REQUEST,
		            "file %" G_GINT64_FORMAT " has no record", file_id);
		return FALSE;
	}

	file_name = wowam_json_string(file, "fileName");
	display_name = wowam_json_string(file, "displayName");

	download_url = resolve_download_url(app, file, mod_id, file_id, error);
	if (NULL == download_url) {
		return FALSE;
	}

	wowam_print_line(WOWAM_STYLE_DIM, "  file %" G_GINT64_FORMAT " \xc2\xb7 %s",
	                 file_id,
	                 (NULL != display_name && '\0' != display_name[0])
	                 	? display_name
	                 	: ((NULL != file_name) ? file_name : "unnamed"));

	if (app->dry_run) {
		g_autofree gchar *target = wowam_format_path(app->addons_dir);

		wowam_print_line(WOWAM_STYLE_DIM, "  would download %s", download_url);
		wowam_print_line(WOWAM_STYLE_DIM, "  would extract into %s", target);
		return TRUE;
	}

	base = g_strdup_printf("%" G_GINT64_FORMAT ".zip", file_id);
	archive = g_build_filename(app->work_dir, base, NULL);

	if (!wowam_api_download(app->api, download_url, archive, error)) {
		return FALSE;
	}

	if (!verify_download(file, archive, error)) {
		return FALSE;
	}

	/* The archive is read here even for a remote install, so the path checks
	 * and the folder list come from the same place either way. */
	zip = wowam_zip_open(archive, error);
	if (NULL == zip) {
		return FALSE;
	}

	if (!wowam_zip_validate_paths(zip, error)) {
		return FALSE;
	}

	folders = wowam_zip_top_level_directories(zip);
	if (0 == folders->len) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_ARCHIVE,
		            "archive for file %" G_GINT64_FORMAT
		            " contains no addon folders", file_id);
		return FALSE;
	}

	/* Clear out the folders this addon owned before, so modules the author
	 * renamed or dropped do not linger and keep loading in game. */
	addon = wowam_state_lookup(app->state, key);
	if (NULL != addon) {
		guint i;

		for (i = 0; i < addon->folders->len; i++) {
			if (!remove_addon_folder(app, g_ptr_array_index(addon->folders, i),
			                         error)) {
				return FALSE;
			}
		}
	}

	if (!wowam_app_require_addons_dir(app, error)) {
		return FALSE;
	}

	wowam_debug("extracting into %s%s%s", app->addons_dir,
	            (NULL != app->host) ? " on " : "",
	            (NULL != app->host) ? app->host : "");

	if (!wowam_fs_extract_archive(app->fs, archive, app->addons_dir, error)) {
		return FALSE;
	}

	/* Record what was actually created, not what the API said it would be. */
	{
		WowamAddon *entry = g_new0(WowamAddon, 1);
		guint i;

		entry->key = g_strdup(key);
		entry->mod_id = mod_id;
		entry->name = g_strdup(mod_name);
		entry->slug = g_strdup(mod_slug);
		entry->file_id = file_id;
		entry->file_name = g_strdup(file_name);
		entry->file_date = g_strdup(wowam_json_string(file, "fileDate"));
		entry->display_name = g_strdup(display_name);
		entry->folders = g_ptr_array_new_with_free_func(g_free);

		for (i = 0; i < folders->len; i++) {
			g_ptr_array_add(entry->folders,
			                g_strdup(g_ptr_array_index(folders, i)));
		}

		wowam_state_put(app->state, entry);
	}

	if (!wowam_app_save_state(app, error)) {
		return FALSE;
	}

	joined = join_strings(folders);
	wowam_print_line(WOWAM_STYLE_GOOD, "  installed %s", joined);
	return TRUE;
}

/* --------------------------------------------------------------------------
 * detect and flavors
 * -------------------------------------------------------------------------- */

gboolean
wowam_cmd_detect(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	g_autoptr(GPtrArray) found = NULL;
	guint i;

	(void)arguments;

	if (!wowam_app_require_fs(app, error)) {
		return FALSE;
	}

	found = wowam_fs_discover_installations(app->fs, error);
	if (NULL == found) {
		return FALSE;
	}

	for (i = 0; i < found->len; i++) {
		const gchar *candidate = g_ptr_array_index(found, i);

		if (wowam_format_is_terminal()) {
			g_autofree gchar *pretty = wowam_format_path(candidate);

			wowam_print_line(WOWAM_STYLE_NAME, "%s", pretty);
		} else {
			/* Piped output stays the literal path, so it can be fed
			 * straight back in as --wow-path. */
			g_print("%s\n", candidate);
		}
	}

	if (0 == found->len) {
		wowam_warn("no World of Warcraft installation found%s%s in any of the usual places",
		           (NULL != app->host) ? " on " : "",
		           (NULL != app->host) ? app->host : "");
		wowam_warn("pass --wow-path, or add wow_path to the configuration file");
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "nothing found");
		return FALSE;
	}

	return TRUE;
}

gboolean
wowam_cmd_flavors(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	g_autoptr(GPtrArray) flavors = NULL;
	g_autoptr(WowamTable) table = NULL;
	guint i;

	(void)arguments;

	if (!wowam_app_require_wow_path(app, error)) {
		return FALSE;
	}

	{
		g_autofree gchar *shortened = NULL;
		g_autofree gchar *pretty = NULL;

		if (wowam_format_is_terminal()) {
			/* "path:  " plus the indent, so the value gets what is left. */
			shortened = wowam_format_path(app->wow_path);
			pretty = wowam_format_elide(shortened, wowam_format_width() - 9);
		} else {
			pretty = g_strdup(app->wow_path);
		}

		/* Two spaces after the colon keep these aligned with each other. */
		wowam_print_line(WOWAM_STYLE_PLAIN, "host:  %s",
		                 wowam_app_host_label(app));
		wowam_print_line(WOWAM_STYLE_PLAIN, "path:  %s", pretty);
	}

	wowam_print_rule();

	flavors = wowam_flavor_detect(app->fs, app->wow_path, error);
	if (NULL == flavors) {
		return FALSE;
	}

	table = wowam_table_new();
	wowam_table_column(table, "DIRECTORY", WOWAM_ALIGN_LEFT, WOWAM_STYLE_NAME, FALSE);
	wowam_table_column(table, "FLAVOR", WOWAM_ALIGN_LEFT, WOWAM_STYLE_PLAIN, FALSE);
	wowam_table_column(table, "TYPEID", WOWAM_ALIGN_RIGHT, WOWAM_STYLE_ID, FALSE);
	wowam_table_column(table, "PRODUCT", WOWAM_ALIGN_LEFT, WOWAM_STYLE_DIM, FALSE);
	wowam_table_column(table, "NOTE", WOWAM_ALIGN_LEFT, WOWAM_STYLE_WARN, TRUE);

	for (i = 0; i < flavors->len; i++) {
		const WowamFlavor *flavor = g_ptr_array_index(flavors, i);
		const gchar *product;
		g_autofree gchar *note = NULL;
		g_autofree gchar *type_id = NULL;

		product = (NULL != flavor->product && '\0' != flavor->product[0])
			? flavor->product
			: "-";

		if (!flavor->known) {
			wowam_table_row(table, flavor->directory, "-", "-", product,
			                "unrecognised directory", NULL);
			continue;
		}

		type_id = (flavor->type_id > 0)
			? g_strdup_printf("%d", flavor->type_id)
			: g_strdup("?");

		if (!flavor->from_product) {
			note = g_strdup("flavor inferred from the directory name; no "
			                WOWAM_FLAVOR_INFO_FILE);
		}

		if (flavor->ambiguous) {
			g_autofree gchar *previous = g_steal_pointer(&note);

			note = (NULL != previous)
				? g_strdup_printf("%s; reused across Classic expansions, "
				                  "verify with --type-id", previous)
				: g_strdup("reused across Classic expansions, "
				           "verify with --type-id");
		}

		wowam_table_row(table, flavor->directory, flavor->key, type_id, product,
		                (NULL != note) ? note : "", NULL);
	}

	wowam_table_print(table);

	if (0 == flavors->len) {
		wowam_warn("no flavor directories under %s", app->wow_path);
	}

	return TRUE;
}

/* --------------------------------------------------------------------------
 * search and info
 * -------------------------------------------------------------------------- */

gboolean
wowam_cmd_search(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	g_autoptr(JsonNode) response = NULL;
	g_autoptr(GPtrArray) query = NULL;
	g_autoptr(WowamTable) table = NULL;
	g_autofree gchar *needle = NULL;
	JsonArray *data;
	guint i;

	if (NULL == arguments || NULL == arguments[0]) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "search needs a query\n%s search <query>",
		            WOWAM_PROGRAM_NAME);
		return FALSE;
	}

	if (!wowam_app_require_api(app, error)) {
		return FALSE;
	}

	if (!wowam_app_require_flavor(app, error)) {
		return FALSE;
	}

	needle = g_strjoinv(" ", (gchar **)arguments);

	query = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(query, g_strdup("gameId"));
	g_ptr_array_add(query, g_strdup_printf("%d", WOWAM_WOW_GAME_ID));
	g_ptr_array_add(query, g_strdup("classId"));
	g_ptr_array_add(query, g_strdup_printf("%d", WOWAM_WOW_CLASS_ID));
	g_ptr_array_add(query, g_strdup("gameVersionTypeId"));
	g_ptr_array_add(query, g_strdup_printf("%d", app->type_id));
	g_ptr_array_add(query, g_strdup("sortField"));
	g_ptr_array_add(query, g_strdup_printf("%d", WOWAM_SORT_POPULARITY));
	g_ptr_array_add(query, g_strdup("sortOrder"));
	g_ptr_array_add(query, g_strdup("desc"));
	g_ptr_array_add(query, g_strdup("pageSize"));
	g_ptr_array_add(query, g_strdup_printf("%d", app->opt_page_size));
	g_ptr_array_add(query, g_strdup("index"));
	g_ptr_array_add(query, g_strdup("0"));
	g_ptr_array_add(query, g_strdup("searchFilter"));
	g_ptr_array_add(query, g_strdup(needle));
	g_ptr_array_add(query, NULL);

	response = wowam_api_get(app->api, "v1/mods/search",
	                         (const gchar * const *)query->pdata, error);
	if (NULL == response) {
		return FALSE;
	}

	data = wowam_json_data_array(response);
	if (NULL == data || 0 == json_array_get_length(data)) {
		wowam_say("no addons matching '%s' for %s", needle, app->flavor->key);
		return TRUE;
	}

	table = wowam_table_new();
	wowam_table_column(table, "ID", WOWAM_ALIGN_RIGHT, WOWAM_STYLE_ID, FALSE);
	wowam_table_column(table, "SLUG", WOWAM_ALIGN_LEFT, WOWAM_STYLE_PLAIN, FALSE);
	wowam_table_column(table, "DOWNLOADS", WOWAM_ALIGN_RIGHT, WOWAM_STYLE_DIM, FALSE);
	wowam_table_column(table, "NAME", WOWAM_ALIGN_LEFT, WOWAM_STYLE_NAME, TRUE);

	for (i = 0; i < json_array_get_length(data); i++) {
		JsonObject *mod = json_array_get_object_element(data, i);
		g_autofree gchar *id = NULL;
		g_autofree gchar *downloads = NULL;

		id = g_strdup_printf("%" G_GINT64_FORMAT, wowam_json_int(mod, "id"));

		/* Abbreviated on a terminal, exact when piped: a download count is
		 * for comparing at a glance, but a script may want the number. */
		downloads = wowam_format_is_terminal()
			? wowam_format_count(wowam_json_int(mod, "downloadCount"))
			: g_strdup_printf("%" G_GINT64_FORMAT,
			                  wowam_json_int(mod, "downloadCount"));

		wowam_table_row(table, id,
		                (NULL != wowam_json_string(mod, "slug"))
		                	? wowam_json_string(mod, "slug") : "-",
		                downloads,
		                (NULL != wowam_json_string(mod, "name"))
		                	? wowam_json_string(mod, "name") : "-",
		                NULL);
	}

	wowam_table_print(table);
	return TRUE;
}

gboolean
wowam_cmd_info(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	g_autoptr(JsonNode) response = NULL;
	g_autoptr(WowamTable) table = NULL;
	JsonObject *data;
	JsonArray *authors;
	JsonArray *indexes;
	g_autoptr(GString) author_names = NULL;
	gint64 mod_id = 0;
	guint i;

	if (NULL == arguments || NULL == arguments[0] || NULL != arguments[1]) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "info needs exactly one addon\n%s info <id|slug>",
		            WOWAM_PROGRAM_NAME);
		return FALSE;
	}

	if (!wowam_app_require_api(app, error)) {
		return FALSE;
	}

	if (!wowam_app_require_flavor(app, error)) {
		return FALSE;
	}

	if (!resolve_mod_id(app, arguments[0], &mod_id, error)) {
		return FALSE;
	}

	response = fetch_mod(app, mod_id, error);
	if (NULL == response) {
		return FALSE;
	}

	data = wowam_json_data_object(response);
	if (NULL == data) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_API_REQUEST,
		            "project %" G_GINT64_FORMAT " has no record", mod_id);
		return FALSE;
	}

	author_names = g_string_new(NULL);
	authors = wowam_json_array(data, "authors");
	for (i = 0; NULL != authors && i < json_array_get_length(authors); i++) {
		JsonObject *author = json_array_get_object_element(authors, i);
		const gchar *name = wowam_json_string(author, "name");

		if (NULL == name) {
			continue;
		}

		if (author_names->len > 0) {
			g_string_append(author_names, ", ");
		}

		g_string_append(author_names, name);
	}

	{
		JsonObject *links = wowam_json_object(data, "links");
		const gchar *website = wowam_json_string(links, "websiteUrl");
		const gchar *summary = wowam_json_string(data, "summary");
		g_autofree gchar *downloads = NULL;
		g_autofree gchar *flavor = NULL;

		downloads = wowam_format_count(wowam_json_int(data, "downloadCount"));
		flavor = g_strdup_printf("%s (gameVersionTypeId %d)",
		                         app->flavor->key, app->type_id);

		wowam_print_field("name", FIELD_WIDTH, "%s",
		                  wowam_json_string(data, "name"));
		wowam_print_field("slug", FIELD_WIDTH, "%s",
		                  wowam_json_string(data, "slug"));
		wowam_print_field("id", FIELD_WIDTH, "%" G_GINT64_FORMAT,
		                  wowam_json_int(data, "id"));
		wowam_print_field("authors", FIELD_WIDTH, "%s", author_names->str);
		wowam_print_field("downloads", FIELD_WIDTH, "%s", downloads);
		wowam_print_field("flavor", FIELD_WIDTH, "%s", flavor);
		wowam_print_field("url", FIELD_WIDTH, "%s",
		                  (NULL != website) ? website : "");

		if (NULL != summary && '\0' != summary[0]) {
			wowam_print_field("summary", FIELD_WIDTH, "%s", summary);
		}
	}

	wowam_print_rule();

	table = wowam_table_new();
	wowam_table_column(table, "FILE", WOWAM_ALIGN_RIGHT, WOWAM_STYLE_ID, FALSE);
	wowam_table_column(table, "VERSION", WOWAM_ALIGN_LEFT, WOWAM_STYLE_PLAIN, FALSE);
	wowam_table_column(table, "FILENAME", WOWAM_ALIGN_LEFT, WOWAM_STYLE_DIM, TRUE);

	/* latestFilesIndexes carries one entry per game version, so a file that
	 * supports several appears several times.  Collapse them: the file is
	 * what gets installed, and its versions belong on one line. */
	{
		g_autoptr(GHashTable) versions = NULL;
		g_autoptr(GHashTable) filenames = NULL;
		g_autoptr(GPtrArray) order = NULL;

		versions = g_hash_table_new_full(g_int64_hash, g_int64_equal,
		                                 g_free, g_free);
		filenames = g_hash_table_new_full(g_int64_hash, g_int64_equal,
		                                  g_free, g_free);
		order = g_ptr_array_new_with_free_func(g_free);

		indexes = wowam_json_array(data, "latestFilesIndexes");
		for (i = 0; NULL != indexes && i < json_array_get_length(indexes); i++) {
			JsonObject *entry = json_array_get_object_element(indexes, i);
			const gchar *version;
			const gchar *filename;
			gchar *existing;
			gint64 file_id;

			if (app->type_id != (gint)wowam_json_int(entry, "gameVersionTypeId")) {
				continue;
			}

			file_id = wowam_json_int(entry, "fileId");
			version = wowam_json_string(entry, "gameVersion");
			filename = wowam_json_string(entry, "filename");

			existing = g_hash_table_lookup(versions, &file_id);
			if (NULL == existing) {
				gint64 *key = g_new(gint64, 1);

				*key = file_id;
				g_hash_table_insert(versions, key,
				                    g_strdup((NULL != version) ? version : "-"));

				key = g_new(gint64, 1);
				*key = file_id;
				g_hash_table_insert(filenames, key,
				                    g_strdup((NULL != filename) ? filename : "-"));

				g_ptr_array_add(order,
				                g_strdup_printf("%" G_GINT64_FORMAT, file_id));
			} else if (NULL != version) {
				g_autofree gchar *joined = NULL;
				gint64 *key = g_new(gint64, 1);

				joined = g_strdup_printf("%s, %s", existing, version);
				*key = file_id;
				g_hash_table_insert(versions, key, g_steal_pointer(&joined));
			}
		}

		for (i = 0; i < order->len; i++) {
			const gchar *text = g_ptr_array_index(order, i);
			gint64 file_id = g_ascii_strtoll(text, NULL, 10);

			wowam_table_row(table, text,
			                (const gchar *)g_hash_table_lookup(versions, &file_id),
			                (const gchar *)g_hash_table_lookup(filenames, &file_id),
			                NULL);
		}
	}

	if (0 == wowam_table_rows(table)) {
		wowam_print_line(WOWAM_STYLE_WARN, "no files published for %s",
		                 app->flavor->key);
		return TRUE;
	}

	wowam_table_print(table);
	return TRUE;
}

/* --------------------------------------------------------------------------
 * install
 * -------------------------------------------------------------------------- */

gboolean
wowam_cmd_install(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	gsize i;

	if (NULL == arguments || NULL == arguments[0]) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "install needs at least one addon\n%s install <id|slug>...",
		            WOWAM_PROGRAM_NAME);
		return FALSE;
	}

	if (!wowam_app_require_api(app, error)
	    || !wowam_app_require_state(app, error)
	    || !wowam_app_require_addons_dir(app, error)) {
		return FALSE;
	}

	for (i = 0; NULL != arguments[i]; i++) {
		g_autoptr(JsonNode) response = NULL;
		g_autofree gchar *name = NULL;
		g_autofree gchar *slug = NULL;
		JsonObject *data;
		gint64 mod_id = 0;
		gint64 file_id = 0;

		if (!resolve_mod_id(app, arguments[i], &mod_id, error)) {
			return FALSE;
		}

		response = fetch_mod(app, mod_id, error);
		if (NULL == response) {
			return FALSE;
		}

		data = wowam_json_data_object(response);
		name = g_strdup(wowam_json_string(data, "name"));
		slug = g_strdup(wowam_json_string(data, "slug"));

		if (NULL == slug) {
			g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_API_REQUEST,
			            "project %" G_GINT64_FORMAT " has no slug", mod_id);
			return FALSE;
		}

		wowam_print_line(WOWAM_STYLE_NAME, "%s",
		                 (NULL != name) ? name : slug);
		wowam_print_line(WOWAM_STYLE_DIM, "  %s \xc2\xb7 %" G_GINT64_FORMAT,
		                 slug, mod_id);

		if (!latest_file_id(app, mod_id, &file_id, error)) {
			return FALSE;
		}

		if (0 == file_id) {
			wowam_warn("  no file for %s (gameVersionTypeId %d)",
			           app->flavor->key, app->type_id);
			continue;
		}

		if (!install_file(app, slug, mod_id, file_id, name, slug, error)) {
			return FALSE;
		}
	}

	return TRUE;
}

/* --------------------------------------------------------------------------
 * list, outdated and update
 * -------------------------------------------------------------------------- */

gboolean
wowam_cmd_list(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	g_autoptr(WowamTable) table = NULL;
	GPtrArray *addons;
	guint i;

	(void)arguments;

	if (!wowam_app_require_state(app, error)) {
		return FALSE;
	}

	if (0 == wowam_state_count(app->state)) {
		wowam_say("nothing managed for %s", app->flavor->directory);
		return TRUE;
	}

	table = wowam_table_new();
	wowam_table_column(table, "ADDON", WOWAM_ALIGN_LEFT, WOWAM_STYLE_NAME, FALSE);
	wowam_table_column(table, "ID", WOWAM_ALIGN_RIGHT, WOWAM_STYLE_ID, FALSE);
	wowam_table_column(table, "FILE", WOWAM_ALIGN_RIGHT, WOWAM_STYLE_ID, FALSE);
	wowam_table_column(table, "FOLDERS", WOWAM_ALIGN_LEFT, WOWAM_STYLE_DIM, TRUE);

	addons = wowam_state_addons(app->state);
	for (i = 0; i < addons->len; i++) {
		const WowamAddon *addon = g_ptr_array_index(addons, i);
		g_autofree gchar *mod_id = NULL;
		g_autofree gchar *file_id = NULL;
		g_autofree gchar *folders = NULL;

		mod_id = g_strdup_printf("%" G_GINT64_FORMAT, addon->mod_id);
		file_id = g_strdup_printf("%" G_GINT64_FORMAT, addon->file_id);
		folders = join_strings(addon->folders);

		wowam_table_row(table, addon->key, mod_id, file_id, folders, NULL);
	}

	wowam_table_print(table);
	wowam_print_rule();
	wowam_print_line(WOWAM_STYLE_DIM, "%u managed for %s",
	                 wowam_state_count(app->state), app->flavor->directory);
	return TRUE;
}

/* Resolves command line arguments to managed addons, defaulting to all of
 * them.  Returns borrowed pointers. */
static GPtrArray *
select_addons(
    WowamApp             *app,
    const gchar * const  *arguments
){
	GPtrArray *selected;
	GPtrArray *all;
	gsize i;
	guint j;

	selected = g_ptr_array_new();
	all = wowam_state_addons(app->state);

	if (NULL == arguments || NULL == arguments[0]) {
		for (j = 0; j < all->len; j++) {
			g_ptr_array_add(selected, g_ptr_array_index(all, j));
		}

		return selected;
	}

	for (i = 0; NULL != arguments[i]; i++) {
		WowamAddon *addon;

		addon = wowam_state_lookup(app->state, arguments[i]);

		/* A numeric project id may also name a managed addon. */
		if (NULL == addon && is_all_digits(arguments[i])) {
			addon = wowam_state_lookup_by_mod_id(app->state,
				g_ascii_strtoll(arguments[i], NULL, 10));
		}

		if (NULL == addon) {
			wowam_warn("not managed for %s: %s", app->flavor->directory,
			           arguments[i]);
			continue;
		}

		g_ptr_array_add(selected, addon);
	}

	return selected;
}

typedef struct {
	WowamAddon *addon;
	gint64      available;
} PendingUpdate;

/* Asks the API for the newest file of every selected addon and returns the
 * ones whose file id moved. */
static GPtrArray *
collect_updates(
    WowamApp       *app,
    GPtrArray      *selected,
    GError        **error
){
	g_autoptr(GPtrArray) updates = NULL;
	guint i;

	updates = g_ptr_array_new_with_free_func(g_free);

	for (i = 0; i < selected->len; i++) {
		WowamAddon *addon = g_ptr_array_index(selected, i);
		gint64 available = 0;

		if (addon->mod_id <= 0) {
			wowam_warn("state entry '%s' has no mod_id; skipping", addon->key);
			continue;
		}

		if (!latest_file_id(app, addon->mod_id, &available, error)) {
			return NULL;
		}

		if (0 == available) {
			wowam_warn("%s: no file for %s any more", addon->key,
			           app->flavor->key);
			continue;
		}

		if (available != addon->file_id) {
			PendingUpdate *pending = g_new0(PendingUpdate, 1);

			pending->addon = addon;
			pending->available = available;
			g_ptr_array_add(updates, pending);
		}
	}

	return g_steal_pointer(&updates);
}

gboolean
wowam_cmd_outdated(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	g_autoptr(GPtrArray) selected = NULL;
	g_autoptr(GPtrArray) updates = NULL;
	g_autoptr(WowamTable) table = NULL;
	guint i;

	if (!wowam_app_require_api(app, error)
	    || !wowam_app_require_state(app, error)) {
		return FALSE;
	}

	if (0 == wowam_state_count(app->state)) {
		wowam_say("nothing managed for %s", app->flavor->directory);
		return TRUE;
	}

	selected = select_addons(app, arguments);
	if (0 == selected->len) {
		wowam_say("nothing managed for %s", app->flavor->directory);
		return TRUE;
	}

	updates = collect_updates(app, selected, error);
	if (NULL == updates) {
		return FALSE;
	}

	if (0 == updates->len) {
		wowam_say("everything is up to date for %s", app->flavor->directory);
		return TRUE;
	}

	table = wowam_table_new();
	wowam_table_column(table, "ADDON", WOWAM_ALIGN_LEFT, WOWAM_STYLE_NAME, FALSE);
	wowam_table_column(table, "ID", WOWAM_ALIGN_RIGHT, WOWAM_STYLE_ID, FALSE);
	wowam_table_column(table, "INSTALLED", WOWAM_ALIGN_RIGHT, WOWAM_STYLE_DIM, FALSE);
	wowam_table_column(table, "AVAILABLE", WOWAM_ALIGN_RIGHT, WOWAM_STYLE_GOOD, FALSE);

	for (i = 0; i < updates->len; i++) {
		const PendingUpdate *pending = g_ptr_array_index(updates, i);
		g_autofree gchar *mod_id = NULL;
		g_autofree gchar *installed = NULL;
		g_autofree gchar *available = NULL;

		mod_id = g_strdup_printf("%" G_GINT64_FORMAT, pending->addon->mod_id);
		installed = g_strdup_printf("%" G_GINT64_FORMAT, pending->addon->file_id);
		available = g_strdup_printf("%" G_GINT64_FORMAT, pending->available);

		wowam_table_row(table, pending->addon->key, mod_id, installed,
		                available, NULL);
	}

	wowam_table_print(table);
	wowam_print_rule();
	wowam_print_line(WOWAM_STYLE_WARN, "%u of %u addon(s) have a newer file",
	                 updates->len, wowam_state_count(app->state));
	return TRUE;
}

gboolean
wowam_cmd_update(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	g_autoptr(GPtrArray) selected = NULL;
	g_autoptr(GPtrArray) updates = NULL;
	guint i;

	if (!wowam_app_require_api(app, error)
	    || !wowam_app_require_state(app, error)) {
		return FALSE;
	}

	if (0 == wowam_state_count(app->state)) {
		wowam_say("nothing managed for %s", app->flavor->directory);
		return TRUE;
	}

	selected = select_addons(app, arguments);
	if (0 == selected->len) {
		wowam_say("nothing to update for %s", app->flavor->directory);
		return TRUE;
	}

	updates = collect_updates(app, selected, error);
	if (NULL == updates) {
		return FALSE;
	}

	if (0 == updates->len) {
		wowam_say("everything is up to date for %s", app->flavor->directory);
		return TRUE;
	}

	for (i = 0; i < updates->len; i++) {
		const PendingUpdate *pending = g_ptr_array_index(updates, i);
		g_autofree gchar *key = g_strdup(pending->addon->key);
		g_autofree gchar *name = g_strdup(pending->addon->name);
		g_autofree gchar *slug = g_strdup(pending->addon->slug);
		gint64 mod_id = pending->addon->mod_id;
		gint64 installed = pending->addon->file_id;

		wowam_print_line(WOWAM_STYLE_NAME, "%s",
		                 (NULL != name && '\0' != name[0]) ? name : key);
		wowam_print_line(WOWAM_STYLE_DIM,
		                 "  %" G_GINT64_FORMAT " \xe2\x86\x92 %" G_GINT64_FORMAT,
		                 installed, pending->available);

		if (!install_file(app, key, mod_id, pending->available, name,
		                  (NULL != slug) ? slug : key, error)) {
			return FALSE;
		}
	}

	return TRUE;
}

/* --------------------------------------------------------------------------
 * remove
 * -------------------------------------------------------------------------- */

gboolean
wowam_cmd_remove(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	g_autoptr(GPtrArray) selected = NULL;
	g_autoptr(GPtrArray) keys = NULL;
	guint i;

	if (NULL == arguments || NULL == arguments[0]) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "remove needs at least one addon\n%s remove <addon>...",
		            WOWAM_PROGRAM_NAME);
		return FALSE;
	}

	if (!wowam_app_require_state(app, error)) {
		return FALSE;
	}

	if (0 == wowam_state_count(app->state)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "nothing managed for %s", app->flavor->directory);
		return FALSE;
	}

	selected = select_addons(app, arguments);
	if (0 == selected->len) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "nothing to remove");
		return FALSE;
	}

	/* Copy the keys first: removing an entry invalidates the borrowed
	 * pointers in the selection. */
	keys = g_ptr_array_new_with_free_func(g_free);
	for (i = 0; i < selected->len; i++) {
		const WowamAddon *addon = g_ptr_array_index(selected, i);

		g_ptr_array_add(keys, g_strdup(addon->key));
	}

	for (i = 0; i < keys->len; i++) {
		const gchar *key = g_ptr_array_index(keys, i);
		WowamAddon *addon = wowam_state_lookup(app->state, key);
		g_autofree gchar *joined = NULL;
		guint j;

		if (NULL == addon) {
			continue;
		}

		joined = (addon->folders->len > 0)
			? join_strings(addon->folders)
			: g_strdup("(no folders recorded)");

		wowam_print_line(WOWAM_STYLE_NAME, "%s", key);
		wowam_print_line(WOWAM_STYLE_DIM, "  %s", joined);

		{
			g_autofree gchar *target = wowam_format_path(app->addons_dir);

			if (!wowam_confirm("  delete %u folder(s) from %s?",
			                   addon->folders->len, target)) {
				wowam_print_line(WOWAM_STYLE_WARN, "  skipped");
				continue;
			}
		}

		for (j = 0; j < addon->folders->len; j++) {
			if (!remove_addon_folder(app, g_ptr_array_index(addon->folders, j),
			                         error)) {
				return FALSE;
			}
		}

		if (!app->dry_run) {
			wowam_state_remove(app->state, key);

			if (!wowam_app_save_state(app, error)) {
				return FALSE;
			}

			wowam_print_line(WOWAM_STYLE_GOOD, "  removed");
		}
	}

	return TRUE;
}

/* --------------------------------------------------------------------------
 * adopt
 * -------------------------------------------------------------------------- */

/* Computes a folder's candidate fingerprints and records them.  Which files
 * contribute is only partly known, so both rules are offered and the server
 * matches what it can; see docs/fingerprinting.org.  Extra values cost
 * nothing. */
static void
add_folder_fingerprints(
    const gchar    *staged_folder,
    const gchar    *folder,
    GArray         *fingerprints,
    GHashTable     *owners
){
	guint32 values[2];
	gsize count;
	gsize i;

	count = 0;
	if (wowam_murmur2_fingerprint_addon(staged_folder, &values[count], NULL, NULL)) {
		count++;
	}

	if (wowam_murmur2_fingerprint_folder(staged_folder, NULL, TRUE,
	                                     &values[count], NULL, NULL)) {
		count++;
	}

	for (i = 0; i < count; i++) {
		/* A folder with no contributing files hashes to 0, which is not a
		 * fingerprint the server knows anything about. */
		if (0 == values[i]) {
			continue;
		}

		if (g_hash_table_contains(owners, GUINT_TO_POINTER(values[i]))) {
			continue;
		}

		g_hash_table_insert(owners, GUINT_TO_POINTER(values[i]), g_strdup(folder));
		g_array_append_val(fingerprints, values[i]);
		wowam_debug("%s -> %u", folder, values[i]);
	}
}

gboolean
wowam_cmd_adopt(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	g_autoptr(GPtrArray) folders = NULL;
	g_autoptr(GPtrArray) unmanaged = NULL;
	g_autoptr(GArray) fingerprints = NULL;
	g_autoptr(GHashTable) owners = NULL;
	g_autofree gchar *staging = NULL;
	g_autoptr(GString) body = NULL;
	g_autoptr(JsonNode) response = NULL;
	g_autoptr(WowamTable) table = NULL;
	JsonObject *data;
	JsonArray *matches;
	guint i;
	guint remaining = 0;

	(void)arguments;

	if (!wowam_app_require_api(app, error)
	    || !wowam_app_require_state(app, error)) {
		return FALSE;
	}

	if (!wowam_fs_is_dir(app->fs, app->addons_dir)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "no AddOns directory at %s%s%s", app->addons_dir,
		            (NULL != app->host) ? " on " : "",
		            (NULL != app->host) ? app->host : "");
		return FALSE;
	}

	folders = wowam_fs_list_directories(app->fs, app->addons_dir, NULL, error);
	if (NULL == folders) {
		return FALSE;
	}

	/* Hashing needs the file bytes locally, so a remote installation hands
	 * them over in one stream rather than one call per file. */
	staging = wowam_fs_stage_addon_files(app->fs, app->addons_dir, error);
	if (NULL == staging) {
		return FALSE;
	}

	unmanaged = g_ptr_array_new_with_free_func(g_free);
	fingerprints = g_array_new(FALSE, FALSE, sizeof(guint32));
	owners = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);

	for (i = 0; i < folders->len; i++) {
		const gchar *folder = g_ptr_array_index(folders, i);
		const WowamAddon *owner;
		g_autofree gchar *staged = NULL;

		/* Blizzard ships its own addons in here; they have no CurseForge
		 * project and will simply not match. */
		owner = wowam_state_owner_of_folder(app->state, folder);
		if (NULL != owner) {
			wowam_debug("%s already managed by %s", folder, owner->key);
			continue;
		}

		g_ptr_array_add(unmanaged, g_strdup(folder));

		staged = g_build_filename(staging, folder, NULL);
		if (!g_file_test(staged, G_FILE_TEST_IS_DIR)) {
			wowam_debug("%s has no fingerprintable files", folder);
			continue;
		}

		add_folder_fingerprints(staged, folder, fingerprints, owners);
	}

	if (0 == unmanaged->len) {
		g_autofree gchar *pretty = wowam_format_path(app->addons_dir);

		wowam_print_line(WOWAM_STYLE_GOOD,
		                 "every addon folder in %s is already managed", pretty);
		return TRUE;
	}

	wowam_print_line(WOWAM_STYLE_DIM,
	                 "%u unmanaged folder(s), %u fingerprint(s)",
	                 unmanaged->len, fingerprints->len);

	if (0 == fingerprints->len) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "no fingerprintable addon folders found");
		return FALSE;
	}

	body = g_string_new("{\"fingerprints\":[");
	for (i = 0; i < fingerprints->len; i++) {
		if (i > 0) {
			g_string_append_c(body, ',');
		}

		g_string_append_printf(body, "%u", g_array_index(fingerprints, guint32, i));
	}
	g_string_append(body, "]}");

	{
		g_autofree gchar *path = g_strdup_printf("v1/fingerprints/%d",
		                                         WOWAM_WOW_GAME_ID);

		response = wowam_api_post(app->api, path, body->str, error);
	}

	if (NULL == response) {
		return FALSE;
	}

	data = wowam_json_data_object(response);
	matches = wowam_json_array(data, "exactMatches");

	wowam_print_line(WOWAM_STYLE_DIM, "CurseForge matched %u file(s)",
	                 (NULL != matches) ? json_array_get_length(matches) : 0);

	if (wowam_log_is_verbose()) {
		JsonArray *recognised = wowam_json_array(data, "exactFingerprints");

		for (i = 0; NULL != recognised && i < json_array_get_length(recognised); i++) {
			guint32 value = (guint32)json_array_get_int_element(recognised, i);
			const gchar *folder;

			folder = g_hash_table_lookup(owners, GUINT_TO_POINTER(value));
			wowam_debug("recognised %s (%u)",
			            (NULL != folder) ? folder : "?", value);
		}
	}

	if (NULL == matches || 0 == json_array_get_length(matches)) {
		wowam_print_line(WOWAM_STYLE_WARN,
		                 "nothing to adopt.  If you expected matches, "
		                 "see docs/fingerprinting.org");
		return TRUE;
	}

	wowam_print_rule();

	/* The project name is the least useful column and the widest - CurseForge
	 * names carry long parenthetical suffixes - so it shrinks first and the
	 * slug and folders, which are what the state file keys on and what lands
	 * on disk, keep their width. */
	table = wowam_table_new();
	wowam_table_column(table, "ADDON", WOWAM_ALIGN_LEFT, WOWAM_STYLE_PLAIN, TRUE);
	/* The slug never shrinks: it is the value a reader copies into the next
	 * command, and a truncated one is worse than useless. */
	wowam_table_column(table, "SLUG", WOWAM_ALIGN_LEFT, WOWAM_STYLE_NAME, FALSE);
	wowam_table_column(table, "FOLDERS", WOWAM_ALIGN_LEFT, WOWAM_STYLE_DIM, TRUE);

	for (i = 0; i < json_array_get_length(matches); i++) {
		JsonObject *match = json_array_get_object_element(matches, i);
		JsonObject *file;
		JsonArray *modules;
		g_autoptr(GPtrArray) present = NULL;
		g_autoptr(JsonNode) mod_response = NULL;
		JsonObject *mod;
		g_autofree gchar *joined = NULL;
		const gchar *mod_name;
		const gchar *mod_slug;
		gint64 mod_id;
		gint64 file_id;
		guint j;

		mod_id = wowam_json_int(match, "id");
		file = wowam_json_object(match, "file");
		file_id = wowam_json_int(file, "id");
		modules = wowam_json_array(file, "modules");

		/* Keep only the modules actually on disk: a file record can list
		 * folders this installation does not have. */
		present = g_ptr_array_new_with_free_func(g_free);
		for (j = 0; NULL != modules && j < json_array_get_length(modules); j++) {
			JsonObject *module = json_array_get_object_element(modules, j);
			const gchar *name = wowam_json_string(module, "name");
			guint k;

			if (NULL == name) {
				continue;
			}

			for (k = 0; k < folders->len; k++) {
				if (0 == g_strcmp0(name, g_ptr_array_index(folders, k))) {
					g_ptr_array_add(present, g_strdup(name));
					break;
				}
			}
		}

		if (0 == present->len) {
			wowam_debug("match %" G_GINT64_FORMAT " has no folders on disk; skipping",
			            mod_id);
			continue;
		}

		mod_response = fetch_mod(app, mod_id, error);
		if (NULL == mod_response) {
			return FALSE;
		}

		mod = wowam_json_data_object(mod_response);
		mod_name = wowam_json_string(mod, "name");
		mod_slug = wowam_json_string(mod, "slug");

		if (NULL == mod_slug) {
			continue;
		}

		joined = join_strings(present);
		wowam_table_row(table, (NULL != mod_name) ? mod_name : mod_slug,
		                mod_slug, joined, NULL);

		if (app->dry_run) {
			continue;
		}

		{
			WowamAddon *addon = g_new0(WowamAddon, 1);

			addon->key = g_strdup(mod_slug);
			addon->mod_id = mod_id;
			addon->name = g_strdup(mod_name);
			addon->slug = g_strdup(mod_slug);
			addon->file_id = file_id;
			addon->adopted = TRUE;
			addon->folders = g_ptr_array_new_with_free_func(g_free);

			for (j = 0; j < present->len; j++) {
				g_ptr_array_add(addon->folders,
				                g_strdup(g_ptr_array_index(present, j)));
			}

			wowam_state_put(app->state, addon);
		}
	}

	wowam_table_print(table);

	if (!wowam_app_save_state(app, error)) {
		return FALSE;
	}

	wowam_print_rule();
	wowam_print_line(WOWAM_STYLE_GOOD, "claimed %u addon(s)",
	                 wowam_table_rows(table));

	if (app->dry_run) {
		wowam_print_line(WOWAM_STYLE_DIM,
		                 "dry run: nothing was written");
		return TRUE;
	}

	/* A match only claims the folders its own file record lists, so an addon
	 * whose module set changed between releases can leave siblings behind.
	 * Report them rather than let them look managed. */
	for (i = 0; i < unmanaged->len; i++) {
		const gchar *folder = g_ptr_array_index(unmanaged, i);

		if (NULL == wowam_state_owner_of_folder(app->state, folder)) {
			remaining++;
		}
	}

	if (remaining > 0) {
		wowam_print_line(WOWAM_STYLE_WARN, "%u folder(s) still unmanaged",
		                 remaining);
	}

	return TRUE;
}

/* --------------------------------------------------------------------------
 * backup, restore and sync
 * -------------------------------------------------------------------------- */

/* Describes what is about to be archived. */
static WowamBackupManifest *
build_manifest(
    const gchar    *host,
    const gchar    *flavor,
    const gchar    *flavor_directory,
    gint            type_id,
    const gchar    *wow_path,
    guint           folders
){
	g_autoptr(GDateTime) now = NULL;
	WowamBackupManifest *manifest;

	now = g_date_time_new_now_utc();

	manifest = g_new0(WowamBackupManifest, 1);
	manifest->wowam_version = g_strdup(wowam_get_version_string());
	manifest->created = g_date_time_format_iso8601(now);
	manifest->host = g_strdup(host);
	manifest->flavor = g_strdup(flavor);
	manifest->flavor_directory = g_strdup(flavor_directory);
	manifest->game_version_type_id = type_id;
	manifest->wow_path = g_strdup(wow_path);
	manifest->addon_folders = (gint)folders;
	return manifest;
}

/* Writes an archive of one installation.  Shared by backup and by the first
 * half of sync. */
static gboolean
archive_installation(
    WowamFs        *fs,
    const gchar    *host,
    const gchar    *wow_path,
    const WowamFlavor *flavor,
    gint            type_id,
    const gchar    *addons_dir,
    const gchar    *state_path,
    const gchar    *work_dir,
    const gchar    *output,
    gboolean        dry_run,
    gboolean        internal,
    GError        **error
){
	g_autoptr(GPtrArray) folders = NULL;
	g_autoptr(WowamBackupManifest) manifest = NULL;
	g_autofree gchar *pretty = NULL;

	if (!wowam_fs_is_dir(fs, addons_dir)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "no AddOns directory at %s%s%s", addons_dir,
		            wowam_fs_is_remote(fs) ? " on " : "",
		            wowam_fs_is_remote(fs) ? wowam_fs_host(fs) : "");
		return FALSE;
	}

	folders = wowam_fs_list_directories(fs, addons_dir, NULL, error);
	if (NULL == folders) {
		return FALSE;
	}

	if (0 == folders->len) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "no addon folders in %s", addons_dir);
		return FALSE;
	}

	manifest = build_manifest(host, flavor->key, flavor->directory, type_id,
	                          wow_path, folders->len);

	pretty = wowam_format_path(output);

	/* sync's archive is a temporary file in the work directory; naming it
	 * would be noise rather than information. */
	if (!internal) {
		wowam_print_line(WOWAM_STYLE_NAME, "%s", pretty);
	}

	wowam_print_field("  from", 10, "%s \xc2\xb7 %s",
	                  (NULL != host) ? host : "local", flavor->directory);
	wowam_print_field("  folders", 10, "%u", folders->len);

	if (dry_run) {
		if (internal) {
			wowam_print_line(WOWAM_STYLE_DIM, "  would archive %u folder(s)",
			                 folders->len);
		} else {
			wowam_print_line(WOWAM_STYLE_DIM, "  would write %s", pretty);
		}

		return TRUE;
	}

	if (!wowam_backup_create(fs, addons_dir, manifest, state_path, work_dir,
	                         output, error)) {
		return FALSE;
	}

	{
		g_autoptr(GFile) file = g_file_new_for_path(output);
		g_autoptr(GFileInfo) info = NULL;

		info = g_file_query_info(file, G_FILE_ATTRIBUTE_STANDARD_SIZE,
		                         G_FILE_QUERY_INFO_NONE, NULL, NULL);

		if (NULL != info) {
			g_autofree gchar *size = NULL;

			size = g_format_size((guint64)g_file_info_get_size(info));
			wowam_print_field("  size", 10, "%s", size);
		}
	}

	wowam_print_line(WOWAM_STYLE_GOOD, "  %s", internal ? "archived" : "written");
	return TRUE;
}

gboolean
wowam_cmd_backup(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	g_autofree gchar *output = NULL;

	if (NULL != arguments && NULL != arguments[0] && NULL != arguments[1]) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "backup takes at most one file name\n"
		            "%s backup [FILE.tar.zst]", WOWAM_PROGRAM_NAME);
		return FALSE;
	}

	if (!wowam_app_require_flavor(app, error)) {
		return FALSE;
	}

	output = (NULL != arguments && NULL != arguments[0])
		? g_strdup(arguments[0])
		: wowam_backup_default_name(app->host, app->flavor->directory);

	/* Refuse to clobber an existing archive: a backup that silently
	 * overwrites the previous one is not a backup. */
	if (!app->dry_run && g_file_test(output, G_FILE_TEST_EXISTS)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "%s already exists; remove it or choose another name",
		            output);
		return FALSE;
	}

	return archive_installation(app->fs, app->host, app->wow_path, app->flavor,
	                            app->type_id, app->addons_dir, app->state_path,
	                            app->work_dir, output, app->dry_run, FALSE,
	                            error);
}

/* Restores an archive into one installation.  Shared by restore and by the
 * second half of sync. */
static gboolean
restore_archive(
    WowamApp           *app,
    WowamFs            *fs,
    const gchar        *host,
    const WowamFlavor  *flavor,
    const gchar        *addons_dir,
    const gchar        *state_path,
    const gchar        *archive,
    gboolean            internal,
    GError            **error
){
	g_autoptr(WowamBackupManifest) manifest = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	g_autoptr(GPtrArray) existing = NULL;
	g_autofree gchar *pretty = NULL;
	guint overwritten = 0;
	guint i;

	/* Reading the archive validates every member's path before a byte is
	 * written anywhere. */
	folders = wowam_backup_addon_folders(archive, error);
	if (NULL == folders) {
		return FALSE;
	}

	if (0 == folders->len) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_ARCHIVE,
		            "%s contains no addon folders", archive);
		return FALSE;
	}

	manifest = wowam_backup_read_manifest(archive, app->work_dir, error);
	if (NULL == manifest) {
		return FALSE;
	}

	pretty = wowam_format_path(archive);

	/* For sync the archive is ours and seconds old, so its name and
	 * timestamp say nothing the caller does not already know. */
	if (!internal) {
		wowam_print_line(WOWAM_STYLE_NAME, "%s", pretty);
		wowam_print_field("  from", 10, "%s \xc2\xb7 %s",
		                  (NULL != manifest->host) ? manifest->host : "?",
		                  (NULL != manifest->flavor_directory)
		                  	? manifest->flavor_directory : "?");
		wowam_print_field("  created", 10, "%s",
		                  (NULL != manifest->created) ? manifest->created : "?");
	}

	wowam_print_field("  into", 10, "%s \xc2\xb7 %s",
	                  (NULL != host) ? host : "local", flavor->directory);

	/* A Retail backup restored over Classic Era would install addons for the
	 * wrong client.  Warn loudly; the caller still has to confirm. */
	if (NULL != manifest->flavor && 0 != g_strcmp0(manifest->flavor, flavor->key)) {
		wowam_warn("archive is for flavor '%s' but the target is '%s'",
		           manifest->flavor, flavor->key);
	}

	existing = wowam_fs_list_directories(fs, addons_dir, NULL, NULL);
	for (i = 0; i < folders->len; i++) {
		const gchar *folder = g_ptr_array_index(folders, i);
		guint j;

		for (j = 0; NULL != existing && j < existing->len; j++) {
			if (0 == g_strcmp0(folder, g_ptr_array_index(existing, j))) {
				overwritten++;
				break;
			}
		}
	}

	wowam_print_field("  folders", 10, "%u, of which %u already present",
	                  folders->len, overwritten);

	if (app->dry_run) {
		for (i = 0; i < folders->len; i++) {
			wowam_print_line(WOWAM_STYLE_DIM, "  would restore %s",
			                 (const gchar *)g_ptr_array_index(folders, i));
		}

		wowam_print_line(WOWAM_STYLE_DIM, "  dry run: nothing was written");
		return TRUE;
	}

	if (!wowam_confirm("  replace %u folder(s) in %s?", folders->len,
	                   addons_dir)) {
		wowam_print_line(WOWAM_STYLE_WARN, "  cancelled");
		return TRUE;
	}

	if (!wowam_fs_is_dir(fs, addons_dir)
	    && !wowam_fs_make_directory(fs, addons_dir, error)) {
		return FALSE;
	}

	/* Remove the archive's folders first so a file the backup no longer has
	 * does not survive underneath it, matching what install does. */
	for (i = 0; i < folders->len; i++) {
		const gchar *folder = g_ptr_array_index(folders, i);
		g_autofree gchar *target = NULL;

		target = g_build_filename(addons_dir, folder, NULL);
		if (!wowam_fs_exists(fs, target)) {
			continue;
		}

		if (!wowam_fs_remove_tree(fs, target, error)) {
			return FALSE;
		}
	}

	if (!wowam_backup_extract_addons(fs, archive, addons_dir, error)) {
		return FALSE;
	}

	wowam_print_line(WOWAM_STYLE_GOOD, "  restored %u folder(s)", folders->len);

	/* The state travels with the archive, but an existing one is not
	 * replaced without being asked: the addons are on disk either way, and
	 * adopt can reconcile. */
	if (NULL != state_path) {
		gboolean present = g_file_test(state_path, G_FILE_TEST_IS_REGULAR);

		if (present && !app->assume_yes) {
			wowam_print_line(WOWAM_STYLE_DIM,
			                 "  kept the existing state file; --yes replaces it");
		} else if (wowam_backup_extract_state(archive, state_path, error)) {
			wowam_print_line(WOWAM_STYLE_GOOD, "  restored the state file");
		} else if (NULL != error && NULL != *error) {
			return FALSE;
		} else {
			wowam_print_line(WOWAM_STYLE_DIM,
			                 "  archive carried no state file");
		}
	}

	return TRUE;
}

gboolean
wowam_cmd_restore(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	if (NULL == arguments || NULL == arguments[0] || NULL != arguments[1]) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "restore needs exactly one archive\n"
		            "%s restore FILE.tar.zst", WOWAM_PROGRAM_NAME);
		return FALSE;
	}

	if (!g_file_test(arguments[0], G_FILE_TEST_IS_REGULAR)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "not a file: %s", arguments[0]);
		return FALSE;
	}

	if (!wowam_app_require_flavor(app, error)) {
		return FALSE;
	}

	return restore_archive(app, app->fs, app->host, app->flavor,
	                       app->addons_dir, app->state_path, arguments[0],
	                       FALSE, error);
}

/* Which installation directory a sync side should use. */
static const gchar *
side_path(
    WowamApp       *app,
    const gchar    *host,
    const gchar    *explicit_path
){
	const gchar *configured;

	if (NULL != explicit_path && '\0' != explicit_path[0]) {
		return explicit_path;
	}

	if (NULL == app->opt_wow_path || '\0' == app->opt_wow_path[0]) {
		return NULL;
	}

	/* --wow-path names the configured host's installation, so it only
	 * applies to the side that is that host. */
	configured = (NULL != app->host) ? app->host : "local";
	if (0 == g_strcmp0(host, configured)) {
		return app->opt_wow_path;
	}

	return NULL;
}

gboolean
wowam_cmd_sync(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	g_autoptr(WowamSide) source = NULL;
	g_autoptr(WowamSide) destination = NULL;
	g_autofree gchar *archive = NULL;
	const gchar *from;
	const gchar *to;

	(void)arguments;

	if (NULL == app->opt_to || '\0' == app->opt_to[0]) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "sync needs a destination\n"
		            "%s sync --from <host|local> --to <host|local>",
		            WOWAM_PROGRAM_NAME);
		return FALSE;
	}

	/* Without --from, the run's configured host is the source, which is the
	 * reading the configuration already implies. */
	if (!wowam_app_require_fs(app, error)) {
		return FALSE;
	}

	from = (NULL != app->opt_from && '\0' != app->opt_from[0])
		? app->opt_from
		: ((NULL != app->host) ? app->host : "local");
	to = app->opt_to;

	if (0 == g_strcmp0(from, to)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "sync source and destination are both '%s'", from);
		return FALSE;
	}

	/* Each side takes its own --from-path/--to-path.  Failing that it
	 * inherits --wow-path when it is the host the run was configured for,
	 * and otherwise searches the usual layouts. */
	source = wowam_side_open(app, from, side_path(app, from, app->opt_from_path),
	                         app->opt_flavor, error);
	if (NULL == source) {
		return FALSE;
	}

	destination = wowam_side_open(app, to, side_path(app, to, app->opt_to_path),
	                              app->opt_flavor, error);
	if (NULL == destination) {
		return FALSE;
	}

	wowam_print_line(WOWAM_STYLE_NAME, "%s \xe2\x86\x92 %s",
	                 wowam_side_host_label(source),
	                 wowam_side_host_label(destination));

	/* Compressed, because for a remote source it crosses the network and for
	 * a remote destination it crosses again. */
	archive = g_build_filename(app->work_dir, "sync.tar.zst", NULL);

	if (!archive_installation(source->fs, source->host, source->wow_path,
	                          source->flavor, source->type_id,
	                          source->addons_dir, source->state_path,
	                          app->work_dir, archive, app->dry_run, TRUE,
	                          error)) {
		return FALSE;
	}

	if (app->dry_run) {
		/* Nothing was archived, so there is nothing to describe restoring;
		 * saying so beats reporting a restore that cannot have happened. */
		wowam_print_line(WOWAM_STYLE_DIM,
		                 "  dry run: would then restore into %s",
		                 wowam_side_host_label(destination));
		return TRUE;
	}

	return restore_archive(app, destination->fs, destination->host,
	                       destination->flavor, destination->addons_dir,
	                       destination->state_path, archive, TRUE, error);
}

/* --------------------------------------------------------------------------
 * fingerprint
 * -------------------------------------------------------------------------- */

gboolean
wowam_cmd_fingerprint(
    WowamApp             *app,
    const gchar * const  *arguments,
    GError              **error
){
	g_auto(GStrv) extensions = NULL;
	g_autoptr(WowamTable) table = NULL;
	gboolean failed = FALSE;
	gsize i;

	if (NULL == arguments || NULL == arguments[0]) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "fingerprint needs at least one path\n"
		            "%s fingerprint <file|folder>...", WOWAM_PROGRAM_NAME);
		return FALSE;
	}

	if (app->fingerprint_addon && app->fingerprint_folder) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "--addon and --folder are alternatives");
		return FALSE;
	}

	if (app->fingerprint_seed < 0 || app->fingerprint_seed > G_MAXUINT32) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "seed must be between 0 and %u", G_MAXUINT32);
		return FALSE;
	}

	if (NULL != app->fingerprint_extensions) {
		extensions = g_strsplit(app->fingerprint_extensions, ",", -1);
	}

	table = wowam_table_new();
	wowam_table_column(table, "FINGERPRINT", WOWAM_ALIGN_RIGHT,
	                   WOWAM_STYLE_ID, FALSE);

	if (app->fingerprint_addon || app->fingerprint_folder) {
		wowam_table_column(table, "FILES", WOWAM_ALIGN_RIGHT,
		                   WOWAM_STYLE_DIM, FALSE);
	}

	wowam_table_column(table, "PATH", WOWAM_ALIGN_LEFT, WOWAM_STYLE_PLAIN, TRUE);

	for (i = 0; NULL != arguments[i]; i++) {
		g_autoptr(GError) local = NULL;
		guint32 fingerprint = 0;
		gsize count = 0;
		gboolean ok;

		if (app->fingerprint_addon || app->fingerprint_folder) {
			ok = app->fingerprint_addon
				? wowam_murmur2_fingerprint_addon(arguments[i], &fingerprint,
				                                  &count, &local)
				: wowam_murmur2_fingerprint_folder(arguments[i],
				                                   (const gchar * const *)extensions,
				                                   !app->fingerprint_no_recurse,
				                                   &fingerprint, &count, &local);
		} else {
			ok = wowam_murmur2_fingerprint_file(arguments[i],
			                                    (guint32)app->fingerprint_seed,
			                                    !app->fingerprint_raw,
			                                    &fingerprint, &local);
		}

		if (!ok) {
			wowam_error("%s", local->message);
			failed = TRUE;
			continue;
		}

		if (app->quiet) {
			g_print("%u\n", fingerprint);
			continue;
		}

		{
			g_autofree gchar *value = g_strdup_printf("%u", fingerprint);
			g_autofree gchar *files = g_strdup_printf("%" G_GSIZE_FORMAT, count);
			g_autofree gchar *pretty = wowam_format_path(arguments[i]);

			if (app->fingerprint_addon || app->fingerprint_folder) {
				wowam_table_row(table, value, files, pretty, NULL);
			} else {
				wowam_table_row(table, value, pretty, NULL);
			}
		}
	}

	wowam_table_print(table);

	if (failed) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_GENERAL,
		            "could not fingerprint every path");
		return FALSE;
	}

	return TRUE;
}
