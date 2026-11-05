/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-flavor.c - World of Warcraft flavors */

/* World of Warcraft keeps each client build in its own directory under the
 * installation root, and CurseForge identifies each with a
 * gameVersionTypeId.  Both tables below come out of the shipped client; see
 * docs/curseforge-api.org for which parts are observed and which inferred.
 */

#include "wowam.h"

#include <gio/gio.h>

#include <string.h>

typedef struct {
	const gchar    *key;
	gint            type_id;
} FlavorTypeId;

typedef struct {
	const gchar    *directory;
	const gchar    *key;
	gboolean        ambiguous;
} FlavorDirectory;

typedef struct {
	const gchar    *product;
	const gchar    *key;
} FlavorProduct;

/* Lifted verbatim from an object literal in the client's bundles. */
static const FlavorTypeId flavor_type_ids[] = {
	{ "retail",                 517 },
	{ "classic_era",            67408 },
	{ "classic_wotlk",          73713 },
	{ "classic_cataclysm",      77522 },
	{ "classic_mop",            79434 },
	{ "classic_titan_reforged", 81212 },
	{ "bcc_anniversary",        73246 },
	{ "forever",                88568 },
	{ NULL,                     0 }
};

/* Directory names from the agent's kWoWProcessesToFlavorsMappings tables.
 * _ptr_ and _xptr_ are added here because real retail installations have
 * them even though the agent's string table does not list them, and
 * _forever_ because WoW Forever shipped after the agent was built.
 *
 * The _classic_ directory is reused by each Classic progression expansion in
 * turn, so its mapping is a default rather than a fact and is marked
 * ambiguous; --type-id overrides it. */
static const FlavorDirectory flavor_directories[] = {
	{ "_retail_",         "retail",                 FALSE },
	{ "_ptr_",            "retail",                 FALSE },
	{ "_xptr_",           "retail",                 FALSE },
	{ "_classic_",        "classic_mop",            TRUE },
	{ "_classic_ptr_",    "classic_mop",            TRUE },
	{ "_classic_beta_",   "classic_mop",            TRUE },
	{ "_classic_alpha_",  "classic_mop",            TRUE },
	{ "_classic_titan_",  "classic_titan_reforged", FALSE },
	{ "_classic_era_",    "classic_era",            FALSE },
	{ "_classic_era_ptr_", "classic_era",           FALSE },
	{ "_forever_",        "forever",                FALSE },
	{ NULL,               NULL,                     FALSE }
};

/* Product codes as they appear on the second line of a flavor's
 * .flavor.info.  Blizzard writes this, so it beats the directory name.  The
 * codes come from the agent's string table; "wow" and "wowf" are from a
 * real install.  WoW Forever breaks the wow_ naming pattern, so do not
 * guess codes for its test realms - add them when one is seen. */
static const FlavorProduct flavor_products[] = {
	{ "wow",                 "retail" },
	{ "wow_beta",            "retail" },
	{ "wow_ptr",             "retail" },
	{ "wow_xptr",            "retail" },
	{ "wow_classic",         "classic_mop" },
	{ "wow_classic_ptr",     "classic_mop" },
	{ "wow_classic_beta",    "classic_mop" },
	{ "wow_classic_era",     "classic_era" },
	{ "wow_classic_era_ptr", "classic_era" },
	{ "wow_classic_titan",   "classic_titan_reforged" },
	{ "wow_anniversary",     "bcc_anniversary" },
	{ "wowf",                "forever" },
	{ NULL,                  NULL }
};

void
wowam_flavor_free(
    WowamFlavor    *flavor
){
	if (NULL == flavor) {
		return;
	}

	g_free(flavor->directory);
	g_free(flavor->key);
	g_free(flavor->product);
	g_free(flavor);
}

gchar *
wowam_flavor_known_directories(void)
{
	g_autoptr(GString) out = NULL;
	gsize i;

	out = g_string_new(NULL);
	for (i = 0; NULL != flavor_directories[i].directory; i++) {
		if (i > 0) {
			g_string_append_c(out, ' ');
		}

		g_string_append(out, flavor_directories[i].directory);
	}

	return g_strdup(out->str);
}

gint
wowam_flavor_type_id_for_key(
    const gchar    *key
){
	gsize i;

	if (NULL == key) {
		return 0;
	}

	for (i = 0; NULL != flavor_type_ids[i].key; i++) {
		if (0 == g_strcmp0(flavor_type_ids[i].key, key)) {
			return flavor_type_ids[i].type_id;
		}
	}

	return 0;
}

static const FlavorDirectory *
lookup_directory(
    const gchar    *directory
){
	gsize i;

	for (i = 0; NULL != flavor_directories[i].directory; i++) {
		if (0 == g_strcmp0(flavor_directories[i].directory, directory)) {
			return &flavor_directories[i];
		}
	}

	return NULL;
}

static const gchar *
lookup_product(
    const gchar    *product
){
	gsize i;

	if (NULL == product || '\0' == product[0]) {
		return NULL;
	}

	for (i = 0; NULL != flavor_products[i].product; i++) {
		if (0 == g_strcmp0(flavor_products[i].product, product)) {
			return flavor_products[i].key;
		}
	}

	return NULL;
}

/* Reads the product code Blizzard writes into a flavor directory's
 * .flavor.info.  The file is two CRLF terminated lines - a typed header and
 * the code - so the second line is the answer.  Returns NULL when the file is
 * absent, which happens for a directory that is not really a client. */
static gchar *
read_product(
    WowamFs        *fs,
    const gchar    *wow_path,
    const gchar    *directory
){
	g_autofree gchar *path = NULL;
	g_autofree gchar *contents = NULL;
	g_auto(GStrv) lines = NULL;

	path = g_build_filename(wow_path, directory, WOWAM_FLAVOR_INFO_FILE, NULL);
	if (!wowam_fs_is_file(fs, path)) {
		return NULL;
	}

	contents = wowam_fs_read_file(fs, path, NULL);
	if (NULL == contents) {
		return NULL;
	}

	lines = g_strsplit_set(contents, "\r\n", -1);
	if (NULL == lines[0]) {
		return NULL;
	}

	/* g_strsplit_set turns CRLF into an empty field, so scan for the second
	 * non-empty line rather than indexing blindly. */
	{
		gsize i;
		gsize seen = 0;

		for (i = 0; NULL != lines[i]; i++) {
			g_strstrip(lines[i]);

			if ('\0' == lines[i][0]) {
				continue;
			}

			seen++;
			if (2 == seen) {
				return g_strdup(lines[i]);
			}
		}
	}

	return NULL;
}

GPtrArray *
wowam_flavor_detect(
    WowamFs        *fs,
    const gchar    *wow_path,
    GError        **error
){
	g_autoptr(GPtrArray) directories = NULL;
	GPtrArray *flavors;
	guint i;

	g_return_val_if_fail(fs != NULL, NULL);
	g_return_val_if_fail(wow_path != NULL, NULL);

	directories = wowam_fs_list_directories(fs, wow_path, "_*_", error);
	if (NULL == directories) {
		return NULL;
	}

	flavors = g_ptr_array_new_with_free_func((GDestroyNotify)wowam_flavor_free);

	for (i = 0; i < directories->len; i++) {
		const gchar *directory = g_ptr_array_index(directories, i);
		const FlavorDirectory *by_name;
		const gchar *by_product;
		WowamFlavor *flavor;

		flavor = g_new0(WowamFlavor, 1);
		flavor->directory = g_strdup(directory);
		flavor->product = read_product(fs, wow_path, directory);

		by_name = lookup_directory(directory);
		by_product = lookup_product(flavor->product);

		if (NULL != by_product) {
			flavor->key = g_strdup(by_product);
			flavor->from_product = TRUE;
		} else if (NULL != by_name) {
			flavor->key = g_strdup(by_name->key);
		}

		flavor->known = (NULL != flavor->key);
		flavor->ambiguous = (NULL != by_name) && by_name->ambiguous;
		flavor->type_id = wowam_flavor_type_id_for_key(flavor->key);

		g_ptr_array_add(flavors, flavor);
	}

	return flavors;
}

WowamFlavor *
wowam_flavor_resolve(
    WowamFs        *fs,
    const gchar    *wow_path,
    const gchar    *requested,
    GError        **error
){
	g_autoptr(GPtrArray) flavors = NULL;
	g_autoptr(GPtrArray) matches = NULL;
	WowamFlavor *chosen;
	guint i;

	g_return_val_if_fail(fs != NULL, NULL);
	g_return_val_if_fail(wow_path != NULL, NULL);

	flavors = wowam_flavor_detect(fs, wow_path, error);
	if (NULL == flavors) {
		return NULL;
	}

	/* Borrowed pointers; ownership stays with flavors until one is stolen. */
	matches = g_ptr_array_new();

	for (i = 0; i < flavors->len; i++) {
		WowamFlavor *flavor = g_ptr_array_index(flavors, i);

		if (!flavor->known) {
			wowam_debug("ignoring unrecognised flavor directory %s",
			            flavor->directory);
			continue;
		}

		if (NULL == requested || '\0' == requested[0]
		    || 0 == g_strcmp0(requested, flavor->key)
		    || 0 == g_strcmp0(requested, flavor->directory)) {
			g_ptr_array_add(matches, flavor);
		}
	}

	if (0 == matches->len) {
		if (NULL != requested && '\0' != requested[0]) {
			g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
			            "no flavor matching '%s' under %s", requested, wow_path);
		} else {
			g_autofree gchar *known = wowam_flavor_known_directories();

			g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
			            "no World of Warcraft flavor directories under %s\n"
			            "Expected one of: %s", wow_path, known);
		}

		return NULL;
	}

	if (matches->len > 1) {
		g_autoptr(GString) names = g_string_new(NULL);

		for (i = 0; i < matches->len; i++) {
			const WowamFlavor *flavor = g_ptr_array_index(matches, i);

			if (i > 0) {
				g_string_append_c(names, ' ');
			}

			g_string_append(names, flavor->directory);
		}

		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_AMBIGUOUS,
		            "several flavors installed (%s); pick one with --flavor",
		            names->str);
		return NULL;
	}

	/* Steal the match rather than remove it: the array owns its elements and
	 * g_ptr_array_remove_index would free the very thing being returned. */
	chosen = g_ptr_array_index(matches, 0);
	for (i = 0; i < flavors->len; i++) {
		if (chosen == g_ptr_array_index(flavors, i)) {
			(void)g_ptr_array_steal_index(flavors, i);
			break;
		}
	}

	return chosen;
}
