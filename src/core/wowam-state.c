/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-state.c - configuration and the per-flavor addon record */

/* Both files are YAML, which is a deliberate choice rather than a
 * convenience: when wowam gets something wrong, the state is the thing you
 * want to fix in an editor.  Reading goes through libyaml; writing is done
 * by hand, because the document shape is fixed and emitting it directly
 * keeps the output in the layout a person would have written.
 */

#include "wowam.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <yaml.h>

#include <errno.h>
#include <string.h>

struct _WowamConfig {
	GHashTable *values;        /* gchar * -> gchar * */
};

struct _WowamState {
	gchar      *path;
	gchar      *flavor;
	gchar      *flavor_directory;
	gchar      *host;
	gchar      *wow_path;
	gint        game_version_type_id;
	GPtrArray  *addons;        /* WowamAddon *, insertion order */
	GHashTable *by_key;        /* gchar * -> WowamAddon *, borrowed */
};

void
wowam_addon_free(
    WowamAddon *addon
){
	if (NULL == addon) {
		return;
	}

	g_free(addon->key);
	g_free(addon->name);
	g_free(addon->slug);
	g_free(addon->file_name);
	g_free(addon->file_date);
	g_free(addon->display_name);

	if (NULL != addon->folders) {
		g_ptr_array_unref(addon->folders);
	}

	g_free(addon);
}

/* --------------------------------------------------------------------------
 * YAML reading
 * -------------------------------------------------------------------------- */

/* The documents involved are small and their shape is known, so they are
 * parsed as an event stream rather than built into a tree.  This is the
 * nesting the state file uses:
 *
 *   <scalar>: <scalar>        top level metadata
 *   addons:
 *     <key>:
 *       <scalar>: <scalar>
 *       folders:
 *         - <scalar>
 */
typedef enum {
	PARSE_TOP,
	PARSE_TOP_VALUE,
	PARSE_ADDONS,
	PARSE_ADDON,
	PARSE_ADDON_VALUE,
	PARSE_FOLDERS
} ParseState;

static gboolean
yaml_parse_file(
    const gchar     *path,
    yaml_parser_t   *parser,
    FILE           **handle,
    GError         **error
){
	*handle = g_fopen(path, "rb");
	if (NULL == *handle) {
		g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
		            "could not open %s", path);
		return FALSE;
	}

	if (!yaml_parser_initialize(parser)) {
		(void)fclose(*handle);
		*handle = NULL;
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_GENERAL,
		            "could not start the YAML parser");
		return FALSE;
	}

	yaml_parser_set_input_file(parser, *handle);
	return TRUE;
}

WowamConfig *
wowam_config_load(
    const gchar    *path,
    GError        **error
){
	g_autoptr(WowamConfig) config = NULL;
	g_autoptr(GPtrArray) path_stack = NULL;
	yaml_parser_t parser;
	yaml_event_t event;
	FILE *handle = NULL;
	g_autofree gchar *pending = NULL;
	gint depth = 0;
	gboolean want_value = FALSE;
	gboolean done = FALSE;

	config = g_new0(WowamConfig, 1);
	config->values = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);

	/* No configuration file is the normal case, not a failure. */
	if (NULL == path || !g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
		return g_steal_pointer(&config);
	}

	if (!yaml_parse_file(path, &parser, &handle, error)) {
		return NULL;
	}

	/* The keys enclosing the current position, so that a nested mapping
	 * flattens into a dotted key: hosts: { sd-zach: { wow_path: X } }
	 * becomes "hosts.sd-zach.wow_path".  Keeping one flat table means
	 * wowam_config_get() stays a single lookup and callers decide which
	 * keys are hierarchical. */
	path_stack = g_ptr_array_new_with_free_func(g_free);

	while (!done) {
		if (!yaml_parser_parse(&parser, &event)) {
			g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_CONFIG_PARSE,
			            "%s is not valid YAML", path);
			yaml_parser_delete(&parser);
			(void)fclose(handle);
			return NULL;
		}

		/* An if chain rather than a switch: libyaml's event enumeration has
		 * a dozen members and only four matter here. */
		if (YAML_MAPPING_START_EVENT == event.type) {
			depth++;

			/* The key this mapping hangs off becomes a path component. */
			if (depth > 1 && NULL != pending) {
				g_ptr_array_add(path_stack, g_steal_pointer(&pending));
			}

			want_value = FALSE;
		} else if (YAML_MAPPING_END_EVENT == event.type) {
			depth--;

			if (path_stack->len > 0) {
				g_ptr_array_remove_index(path_stack, path_stack->len - 1);
			}

			want_value = FALSE;
		} else if (YAML_SCALAR_EVENT == event.type) {
			if (want_value) {
				if (NULL != pending) {
					g_autofree gchar *key = NULL;

					if (0 == path_stack->len) {
						key = g_steal_pointer(&pending);
					} else {
						g_autoptr(GString) joined = g_string_new(NULL);
						guint i;

						for (i = 0; i < path_stack->len; i++) {
							g_string_append(joined,
								g_ptr_array_index(path_stack, i));
							g_string_append_c(joined, '.');
						}

						g_string_append(joined, pending);
						g_clear_pointer(&pending, g_free);
						key = g_strdup(joined->str);
					}

					g_hash_table_insert(config->values,
						g_steal_pointer(&key),
						g_strndup((const gchar *)event.data.scalar.value,
						          event.data.scalar.length));
				}

				want_value = FALSE;
			} else {
				g_free(pending);
				pending = g_strndup((const gchar *)event.data.scalar.value,
				                    event.data.scalar.length);
				want_value = TRUE;
			}
		} else if (YAML_STREAM_END_EVENT == event.type) {
			done = TRUE;
		}

		yaml_event_delete(&event);
	}

	yaml_parser_delete(&parser);
	(void)fclose(handle);

	return g_steal_pointer(&config);
}

void
wowam_config_free(
    WowamConfig    *config
){
	if (NULL == config) {
		return;
	}

	if (NULL != config->values) {
		g_hash_table_unref(config->values);
	}

	g_free(config);
}

const gchar *
wowam_config_get(
    WowamConfig    *config,
    const gchar    *key
){
	const gchar *value;

	g_return_val_if_fail(key != NULL, NULL);

	if (NULL == config) {
		return NULL;
	}

	value = g_hash_table_lookup(config->values, key);
	if (NULL == value || '\0' == value[0]) {
		return NULL;
	}

	return value;
}

gchar *
wowam_config_default_path(void)
{
	return g_build_filename(g_get_user_config_dir(), WOWAM_PROGRAM_NAME,
	                        "config.yaml", NULL);
}

gchar *
wowam_state_directory(void)
{
	const gchar *state_home;

	/* GLib exposes XDG_STATE_HOME only from 2.72 under a different name on
	 * some versions, so read it directly and fall back the documented way. */
	state_home = g_getenv("XDG_STATE_HOME");
	if (NULL != state_home && '\0' != state_home[0]) {
		return g_build_filename(state_home, WOWAM_PROGRAM_NAME, NULL);
	}

	return g_build_filename(g_get_home_dir(), ".local", "state",
	                        WOWAM_PROGRAM_NAME, NULL);
}

gchar *
wowam_state_path_for(
    const gchar    *host,
    const gchar    *flavor_directory
){
	g_autofree gchar *directory = NULL;
	g_autofree gchar *file = NULL;

	g_return_val_if_fail(flavor_directory != NULL, NULL);

	directory = wowam_state_directory();
	file = g_strdup_printf("%s.yaml", flavor_directory);

	if (NULL == host || '\0' == host[0]) {
		return g_build_filename(directory, "local", file, NULL);
	}

	/* The host names a scope, not a path, so fold anything that is not safe
	 * in a file name into an underscore. */
	{
		g_autofree gchar *scope = g_strdup(host);
		gchar *cursor;

		for (cursor = scope; '\0' != *cursor; cursor++) {
			if (!g_ascii_isalnum(*cursor) && NULL == strchr("._@-", *cursor)) {
				*cursor = '_';
			}
		}

		return g_build_filename(directory, "hosts", scope, file, NULL);
	}
}

static WowamAddon *
addon_new(
    const gchar    *key
){
	WowamAddon *addon;

	addon = g_new0(WowamAddon, 1);
	addon->key = g_strdup(key);
	addon->folders = g_ptr_array_new_with_free_func(g_free);
	return addon;
}

static void
addon_set_field(
    WowamAddon     *addon,
    const gchar    *field,
    const gchar    *value
){
	if (0 == g_strcmp0(field, "mod_id")) {
		addon->mod_id = g_ascii_strtoll(value, NULL, 10);
	} else if (0 == g_strcmp0(field, "file_id")) {
		addon->file_id = g_ascii_strtoll(value, NULL, 10);
	} else if (0 == g_strcmp0(field, "name")) {
		g_free(addon->name);
		addon->name = g_strdup(value);
	} else if (0 == g_strcmp0(field, "slug")) {
		g_free(addon->slug);
		addon->slug = g_strdup(value);
	} else if (0 == g_strcmp0(field, "file_name")) {
		g_free(addon->file_name);
		addon->file_name = g_strdup(value);
	} else if (0 == g_strcmp0(field, "file_date")) {
		g_free(addon->file_date);
		addon->file_date = g_strdup(value);
	} else if (0 == g_strcmp0(field, "display_name")) {
		g_free(addon->display_name);
		addon->display_name = g_strdup(value);
	} else if (0 == g_strcmp0(field, "adopted")) {
		addon->adopted = (0 == g_ascii_strcasecmp(value, "true"));
	}
}

static void
state_set_scalar(
    WowamState     *state,
    const gchar    *key,
    const gchar    *value
){
	if (0 == g_strcmp0(key, "flavor")) {
		g_free(state->flavor);
		state->flavor = g_strdup(value);
	} else if (0 == g_strcmp0(key, "flavor_dir")) {
		g_free(state->flavor_directory);
		state->flavor_directory = g_strdup(value);
	} else if (0 == g_strcmp0(key, "host")) {
		g_free(state->host);
		state->host = g_strdup(value);
	} else if (0 == g_strcmp0(key, "wow_path")) {
		g_free(state->wow_path);
		state->wow_path = g_strdup(value);
	} else if (0 == g_strcmp0(key, "game_version_type_id")) {
		state->game_version_type_id = (gint)g_ascii_strtoll(value, NULL, 10);
	}
}

WowamState *
wowam_state_load(
    const gchar    *path,
    GError        **error
){
	g_autoptr(WowamState) state = NULL;
	yaml_parser_t parser;
	yaml_event_t event;
	FILE *handle = NULL;
	ParseState phase = PARSE_TOP;
	g_autofree gchar *pending_key = NULL;
	WowamAddon *current = NULL;
	gboolean done = FALSE;

	g_return_val_if_fail(path != NULL, NULL);

	state = g_new0(WowamState, 1);
	state->path = g_strdup(path);
	state->addons = g_ptr_array_new_with_free_func((GDestroyNotify)wowam_addon_free);
	state->by_key = g_hash_table_new(g_str_hash, g_str_equal);

	if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
		return g_steal_pointer(&state);
	}

	if (!yaml_parse_file(path, &parser, &handle, error)) {
		return NULL;
	}

	while (!done) {
		if (!yaml_parser_parse(&parser, &event)) {
			g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_CONFIG_PARSE,
			            "%s is not valid YAML", path);
			yaml_parser_delete(&parser);
			(void)fclose(handle);
			return NULL;
		}

		if (YAML_SCALAR_EVENT == event.type) {
			g_autofree gchar *text = g_strndup(
				(const gchar *)event.data.scalar.value,
				event.data.scalar.length);

			switch (phase) {
			case PARSE_TOP:
				if (0 == g_strcmp0(text, "addons")) {
					phase = PARSE_ADDONS;
				} else {
					g_free(pending_key);
					pending_key = g_steal_pointer(&text);
					phase = PARSE_TOP_VALUE;
				}

				break;

			case PARSE_TOP_VALUE:
				state_set_scalar(state, pending_key, text);
				phase = PARSE_TOP;
				break;

			case PARSE_ADDONS:
				/* A key in the addons mapping names one addon. */
				current = addon_new(text);
				wowam_state_put(state, current);
				phase = PARSE_ADDON;
				break;

			case PARSE_ADDON:
				if (0 == g_strcmp0(text, "folders")) {
					phase = PARSE_FOLDERS;
				} else {
					g_free(pending_key);
					pending_key = g_steal_pointer(&text);
					phase = PARSE_ADDON_VALUE;
				}

				break;

			case PARSE_ADDON_VALUE:
				if (NULL != current) {
					addon_set_field(current, pending_key, text);
				}

				phase = PARSE_ADDON;
				break;

			case PARSE_FOLDERS:
				if (NULL != current) {
					g_ptr_array_add(current->folders, g_steal_pointer(&text));
				}

				break;

			default:
				break;
			}
		} else if (YAML_SEQUENCE_END_EVENT == event.type) {
			if (PARSE_FOLDERS == phase) {
				phase = PARSE_ADDON;
			}
		} else if (YAML_MAPPING_END_EVENT == event.type) {
			/* Leaving an addon returns to the addons mapping; leaving that
			 * returns to the top level. */
			if (PARSE_ADDON == phase || PARSE_ADDON_VALUE == phase) {
				phase = PARSE_ADDONS;
				current = NULL;
			} else if (PARSE_ADDONS == phase) {
				phase = PARSE_TOP;
			}
		} else if (YAML_STREAM_END_EVENT == event.type) {
			done = TRUE;
		}

		yaml_event_delete(&event);
	}

	yaml_parser_delete(&parser);
	(void)fclose(handle);

	return g_steal_pointer(&state);
}

void
wowam_state_free(
    WowamState *state
){
	if (NULL == state) {
		return;
	}

	if (NULL != state->by_key) {
		g_hash_table_unref(state->by_key);
	}

	if (NULL != state->addons) {
		g_ptr_array_unref(state->addons);
	}

	g_free(state->path);
	g_free(state->flavor);
	g_free(state->flavor_directory);
	g_free(state->host);
	g_free(state->wow_path);
	g_free(state);
}

void
wowam_state_set_metadata(
    WowamState     *state,
    const gchar    *flavor,
    const gchar    *flavor_directory,
    gint            game_version_type_id,
    const gchar    *host,
    const gchar    *wow_path
){
	g_return_if_fail(state != NULL);

	g_free(state->flavor);
	state->flavor = g_strdup(flavor);
	g_free(state->flavor_directory);
	state->flavor_directory = g_strdup(flavor_directory);
	state->game_version_type_id = game_version_type_id;
	g_free(state->host);
	state->host = g_strdup((NULL != host && '\0' != host[0]) ? host : "local");
	g_free(state->wow_path);
	state->wow_path = g_strdup(wow_path);
}

/* YAML needs quoting for anything that could be read back as another type or
 * that starts with a character the parser treats specially. */
static gchar *
yaml_scalar(
    const gchar    *value
){
	g_autoptr(GString) out = NULL;
	const gchar *cursor;
	gboolean needs_quotes;

	if (NULL == value || '\0' == value[0]) {
		return g_strdup("\"\"");
	}

	needs_quotes = (NULL != strpbrk(value, ":#{}[]&*!|>'\"%@`,\n\t"))
		|| g_ascii_isspace(value[0])
		|| g_ascii_isspace(value[strlen(value) - 1])
		|| '-' == value[0]
		|| '?' == value[0]
		|| g_ascii_isdigit(value[0])
		|| 0 == g_ascii_strcasecmp(value, "true")
		|| 0 == g_ascii_strcasecmp(value, "false")
		|| 0 == g_ascii_strcasecmp(value, "null")
		|| 0 == g_ascii_strcasecmp(value, "yes")
		|| 0 == g_ascii_strcasecmp(value, "no");

	if (!needs_quotes) {
		return g_strdup(value);
	}

	out = g_string_new("\"");
	for (cursor = value; '\0' != *cursor; cursor++) {
		switch (*cursor) {
		case '"':
			g_string_append(out, "\\\"");
			break;

		case '\\':
			g_string_append(out, "\\\\");
			break;

		case '\n':
			g_string_append(out, "\\n");
			break;

		case '\t':
			g_string_append(out, "\\t");
			break;

		default:
			g_string_append_c(out, *cursor);
			break;
		}
	}

	g_string_append_c(out, '"');
	return g_strdup(out->str);
}

gboolean
wowam_state_save(
    WowamState     *state,
    GError        **error
){
	g_autoptr(GString) out = NULL;
	g_autofree gchar *parent = NULL;
	guint i;

	g_return_val_if_fail(state != NULL, FALSE);

	parent = g_path_get_dirname(state->path);
	if (0 != g_mkdir_with_parents(parent, 0755)) {
		g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
		            "could not create %s", parent);
		return FALSE;
	}

	out = g_string_new(NULL);
	g_string_append_printf(out,
		"# wowam state for the %s flavor.  Edit at your own risk.\n",
		(NULL != state->flavor_directory) ? state->flavor_directory : "unknown");

	{
		g_autofree gchar *flavor = yaml_scalar(state->flavor);
		g_autofree gchar *directory = yaml_scalar(state->flavor_directory);
		g_autofree gchar *host = yaml_scalar(state->host);
		g_autofree gchar *wow_path = yaml_scalar(state->wow_path);

		g_string_append_printf(out, "flavor: %s\n", flavor);
		g_string_append_printf(out, "flavor_dir: %s\n", directory);
		g_string_append_printf(out, "game_version_type_id: %d\n",
		                       state->game_version_type_id);
		g_string_append_printf(out, "host: %s\n", host);
		g_string_append_printf(out, "wow_path: %s\n", wow_path);
	}

	if (0 == state->addons->len) {
		g_string_append(out, "addons: {}\n");
	} else {
		g_string_append(out, "addons:\n");

		for (i = 0; i < state->addons->len; i++) {
			const WowamAddon *addon = g_ptr_array_index(state->addons, i);
			g_autofree gchar *key = yaml_scalar(addon->key);
			guint folder;

			g_string_append_printf(out, "  %s:\n", key);
			g_string_append_printf(out, "    mod_id: %" G_GINT64_FORMAT "\n",
			                       addon->mod_id);

			if (NULL != addon->name) {
				g_autofree gchar *value = yaml_scalar(addon->name);

				g_string_append_printf(out, "    name: %s\n", value);
			}

			if (NULL != addon->slug) {
				g_autofree gchar *value = yaml_scalar(addon->slug);

				g_string_append_printf(out, "    slug: %s\n", value);
			}

			g_string_append_printf(out, "    file_id: %" G_GINT64_FORMAT "\n",
			                       addon->file_id);

			if (NULL != addon->file_name) {
				g_autofree gchar *value = yaml_scalar(addon->file_name);

				g_string_append_printf(out, "    file_name: %s\n", value);
			}

			if (NULL != addon->file_date) {
				g_autofree gchar *value = yaml_scalar(addon->file_date);

				g_string_append_printf(out, "    file_date: %s\n", value);
			}

			if (NULL != addon->display_name) {
				g_autofree gchar *value = yaml_scalar(addon->display_name);

				g_string_append_printf(out, "    display_name: %s\n", value);
			}

			if (addon->adopted) {
				g_string_append(out, "    adopted: true\n");
			}

			if (0 == addon->folders->len) {
				g_string_append(out, "    folders: []\n");
			} else {
				g_string_append(out, "    folders:\n");

				for (folder = 0; folder < addon->folders->len; folder++) {
					g_autofree gchar *value = yaml_scalar(
						g_ptr_array_index(addon->folders, folder));

					g_string_append_printf(out, "      - %s\n", value);
				}
			}
		}
	}

	return g_file_set_contents(state->path, out->str, (gssize)out->len, error);
}

guint
wowam_state_count(
    WowamState *state
){
	g_return_val_if_fail(state != NULL, 0);

	return state->addons->len;
}

GPtrArray *
wowam_state_addons(
    WowamState *state
){
	g_return_val_if_fail(state != NULL, NULL);

	return state->addons;
}

WowamAddon *
wowam_state_lookup(
    WowamState     *state,
    const gchar    *key
){
	g_return_val_if_fail(state != NULL, NULL);

	if (NULL == key) {
		return NULL;
	}

	return g_hash_table_lookup(state->by_key, key);
}

WowamAddon *
wowam_state_lookup_by_mod_id(
    WowamState *state,
    gint64      mod_id
){
	guint i;

	g_return_val_if_fail(state != NULL, NULL);

	for (i = 0; i < state->addons->len; i++) {
		WowamAddon *addon = g_ptr_array_index(state->addons, i);

		if (addon->mod_id == mod_id) {
			return addon;
		}
	}

	return NULL;
}

WowamAddon *
wowam_state_owner_of_folder(
    WowamState     *state,
    const gchar    *folder
){
	guint i;

	g_return_val_if_fail(state != NULL, NULL);
	g_return_val_if_fail(folder != NULL, NULL);

	for (i = 0; i < state->addons->len; i++) {
		WowamAddon *addon = g_ptr_array_index(state->addons, i);
		guint j;

		for (j = 0; j < addon->folders->len; j++) {
			if (0 == g_strcmp0(g_ptr_array_index(addon->folders, j), folder)) {
				return addon;
			}
		}
	}

	return NULL;
}

void
wowam_state_put(
    WowamState *state,
    WowamAddon *addon
){
	WowamAddon *existing;

	g_return_if_fail(state != NULL);
	g_return_if_fail(addon != NULL);
	g_return_if_fail(addon->key != NULL);

	existing = g_hash_table_lookup(state->by_key, addon->key);
	if (NULL != existing) {
		guint i;

		for (i = 0; i < state->addons->len; i++) {
			if (existing == g_ptr_array_index(state->addons, i)) {
				/* Replace in place so the file keeps a stable order. */
				g_hash_table_remove(state->by_key, existing->key);
				g_ptr_array_remove_index(state->addons, i);
				break;
			}
		}
	}

	g_ptr_array_add(state->addons, addon);
	g_hash_table_insert(state->by_key, addon->key, addon);
}

void
wowam_state_remove(
    WowamState     *state,
    const gchar    *key
){
	WowamAddon *addon;
	guint i;

	g_return_if_fail(state != NULL);
	g_return_if_fail(key != NULL);

	addon = g_hash_table_lookup(state->by_key, key);
	if (NULL == addon) {
		return;
	}

	g_hash_table_remove(state->by_key, key);

	for (i = 0; i < state->addons->len; i++) {
		if (addon == g_ptr_array_index(state->addons, i)) {
			g_ptr_array_remove_index(state->addons, i);
			return;
		}
	}
}
