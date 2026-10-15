/* test-state.c - GTest suite for configuration and state files.
 *
 * Copyright (C) 2026 Zach Podbielniak
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 */

#include "wowam-state.h"

#include <glib/gstdio.h>

#include <string.h>

/* Writes a file into a throwaway directory and returns its path. */
static gchar *
write_temp(
    const gchar    *name,
    const gchar    *contents
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *directory = NULL;
	gchar *path;

	directory = g_dir_make_tmp("wowam-state-XXXXXX", &error);
	g_assert_no_error(error);

	path = g_build_filename(directory, name, NULL);
	g_file_set_contents(path, contents, -1, &error);
	g_assert_no_error(error);

	return path;
}

static void
test_config_reads_scalars(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(WowamConfig) config = NULL;

	path = write_temp("config.yaml",
		"# a comment\n"
		"api_key: '$2a$10$abcdefg'\n"
		"host: mob-zach\n"
		"flavor: retail\n"
		"wow_path: /games/World of Warcraft\n");

	config = wowam_config_load(path, &error);
	g_assert_no_error(error);
	g_assert_nonnull(config);

	/* The key format CurseForge issues contains dollar signs, which is what
	 * made quoting matter in the first place. */
	g_assert_cmpstr(wowam_config_get(config, "api_key"), ==, "$2a$10$abcdefg");
	g_assert_cmpstr(wowam_config_get(config, "host"), ==, "mob-zach");
	g_assert_cmpstr(wowam_config_get(config, "flavor"), ==, "retail");
	g_assert_cmpstr(wowam_config_get(config, "wow_path"), ==,
	                "/games/World of Warcraft");
	g_assert_null(wowam_config_get(config, "nothing"));
}

/* An absent configuration file is the normal case, not a failure. */
static void
test_config_missing_file(void)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(WowamConfig) config = NULL;

	config = wowam_config_load("/nonexistent/wowam/config.yaml", &error);
	g_assert_no_error(error);
	g_assert_nonnull(config);
	g_assert_null(wowam_config_get(config, "host"));
}

/* An empty value means "not set", so that a commented-out key and a blank
 * one behave the same way. */
static void
test_config_empty_value(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(WowamConfig) config = NULL;

	path = write_temp("config.yaml", "host: ''\nflavor: retail\n");

	config = wowam_config_load(path, &error);
	g_assert_no_error(error);
	g_assert_null(wowam_config_get(config, "host"));
	g_assert_cmpstr(wowam_config_get(config, "flavor"), ==, "retail");
}

static void
test_config_rejects_broken_yaml(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(WowamConfig) config = NULL;

	path = write_temp("config.yaml", "host: [unclosed\n");

	config = wowam_config_load(path, &error);
	g_assert_null(config);
	g_assert_nonnull(error);
}

/* State lives under a per-machine scope so the same flavor on two machines
 * never shares a file. */
static void
test_state_paths_are_scoped(void)
{
	g_autofree gchar *local = NULL;
	g_autofree gchar *remote = NULL;
	g_autofree gchar *awkward = NULL;
	g_autofree gchar *parent = NULL;
	g_autofree gchar *scope = NULL;

	local = wowam_state_path_for(NULL, "_retail_");
	remote = wowam_state_path_for("mob-zach", "_retail_");
	awkward = wowam_state_path_for("user@host:22/weird", "_retail_");

	g_assert_true(NULL != strstr(local, "/local/_retail_.yaml"));
	g_assert_true(NULL != strstr(remote, "/hosts/mob-zach/_retail_.yaml"));
	g_assert_cmpstr(local, !=, remote);

	/* A host names a scope, not a path: everything that is not safe in a
	 * single file name has to be folded away, so an ssh destination with a
	 * port and a path in it cannot write outside hosts/. */
	g_assert_true(NULL != strstr(awkward, "/hosts/"));
	parent = g_path_get_dirname(awkward);
	scope = g_path_get_basename(parent);
	g_assert_cmpstr(scope, ==, "user@host_22_weird");
	g_assert_true(g_str_has_suffix(parent, "/hosts/user@host_22_weird"));
}

static WowamAddon *
make_addon(
    const gchar    *key,
    gint64          mod_id,
    gint64          file_id
){
	WowamAddon *addon;

	addon = g_new0(WowamAddon, 1);
	addon->key = g_strdup(key);
	addon->mod_id = mod_id;
	addon->file_id = file_id;
	addon->folders = g_ptr_array_new_with_free_func(g_free);
	return addon;
}

static void
test_state_round_trip(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(WowamState) written = NULL;
	g_autoptr(WowamState) read_back = NULL;
	WowamAddon *addon;
	const WowamAddon *loaded;

	path = write_temp("_retail_.yaml", "");
	g_assert_cmpint(g_unlink(path), ==, 0);

	written = wowam_state_load(path, &error);
	g_assert_no_error(error);
	wowam_state_set_metadata(written, "retail", "_retail_", 517, "mob-zach",
	                         "/games/World of Warcraft");

	addon = make_addon("deadly-boss-mods", 3358, 5847291);
	addon->name = g_strdup("Deadly Boss Mods (DBM)");
	addon->slug = g_strdup("deadly-boss-mods");
	addon->file_name = g_strdup("DBM-11.1.0.zip");
	addon->file_date = g_strdup("2026-09-30T18:04:11.11Z");
	addon->display_name = g_strdup("DBM 11.1.0");
	g_ptr_array_add(addon->folders, g_strdup("DBM-Core"));
	g_ptr_array_add(addon->folders, g_strdup("DBM-Raids"));
	wowam_state_put(written, addon);

	g_assert_true(wowam_state_save(written, &error));
	g_assert_no_error(error);

	read_back = wowam_state_load(path, &error);
	g_assert_no_error(error);
	g_assert_cmpuint(wowam_state_count(read_back), ==, 1);

	loaded = wowam_state_lookup(read_back, "deadly-boss-mods");
	g_assert_nonnull(loaded);
	g_assert_cmpint(loaded->mod_id, ==, 3358);
	g_assert_cmpint(loaded->file_id, ==, 5847291);
	g_assert_cmpstr(loaded->name, ==, "Deadly Boss Mods (DBM)");
	g_assert_cmpstr(loaded->file_name, ==, "DBM-11.1.0.zip");
	g_assert_cmpstr(loaded->file_date, ==, "2026-09-30T18:04:11.11Z");
	g_assert_cmpstr(loaded->display_name, ==, "DBM 11.1.0");
	g_assert_cmpuint(loaded->folders->len, ==, 2);
	g_assert_cmpstr(g_ptr_array_index(loaded->folders, 0), ==, "DBM-Core");
	g_assert_cmpstr(g_ptr_array_index(loaded->folders, 1), ==, "DBM-Raids");

	g_assert_cmpint(g_unlink(path), ==, 0);
}

/* Addon folder names are author-controlled, so the writer has to quote
 * whatever they contain and the reader has to get it back intact. */
static void
test_state_survives_awkward_names(void)
{
	static const gchar *names[] = {
		"!KalielsTracker",
		"Addon: With Colon",
		"Addon #Hash",
		"Addon \"Quoted\"",
		"Addon 'Single'",
		"123Numeric",
		"true",
		"- Leading Dash",
		"Trailing Space ",
		"Back\\slash",
		NULL
	};
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(WowamState) written = NULL;
	g_autoptr(WowamState) read_back = NULL;
	WowamAddon *addon;
	const WowamAddon *loaded;
	gsize i;

	path = write_temp("_retail_.yaml", "");
	g_assert_cmpint(g_unlink(path), ==, 0);

	written = wowam_state_load(path, &error);
	g_assert_no_error(error);
	wowam_state_set_metadata(written, "retail", "_retail_", 517, NULL, "/x");

	addon = make_addon("awkward", 1, 2);
	addon->name = g_strdup("An addon: with \"everything\" # in it");
	for (i = 0; NULL != names[i]; i++) {
		g_ptr_array_add(addon->folders, g_strdup(names[i]));
	}

	wowam_state_put(written, addon);
	g_assert_true(wowam_state_save(written, &error));
	g_assert_no_error(error);

	read_back = wowam_state_load(path, &error);
	g_assert_no_error(error);

	loaded = wowam_state_lookup(read_back, "awkward");
	g_assert_nonnull(loaded);
	g_assert_cmpstr(loaded->name, ==, "An addon: with \"everything\" # in it");
	g_assert_cmpuint(loaded->folders->len, ==, G_N_ELEMENTS(names) - 1);

	for (i = 0; NULL != names[i]; i++) {
		g_assert_cmpstr(g_ptr_array_index(loaded->folders, i), ==, names[i]);
	}

	g_assert_cmpint(g_unlink(path), ==, 0);
}

static void
test_state_lookup_and_removal(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(WowamState) state = NULL;
	WowamAddon *first;
	WowamAddon *second;

	path = write_temp("_retail_.yaml", "");
	g_assert_cmpint(g_unlink(path), ==, 0);

	state = wowam_state_load(path, &error);
	g_assert_no_error(error);

	first = make_addon("alpha", 10, 100);
	g_ptr_array_add(first->folders, g_strdup("AlphaCore"));
	wowam_state_put(state, first);

	second = make_addon("beta", 20, 200);
	g_ptr_array_add(second->folders, g_strdup("BetaCore"));
	wowam_state_put(state, second);

	g_assert_cmpuint(wowam_state_count(state), ==, 2);
	g_assert_nonnull(wowam_state_lookup(state, "alpha"));
	g_assert_null(wowam_state_lookup(state, "gamma"));

	/* A numeric project id can also name a managed addon. */
	g_assert_nonnull(wowam_state_lookup_by_mod_id(state, 20));
	g_assert_null(wowam_state_lookup_by_mod_id(state, 30));

	/* Folder ownership is what keeps adopt from claiming something twice. */
	g_assert_nonnull(wowam_state_owner_of_folder(state, "BetaCore"));
	g_assert_cmpstr(wowam_state_owner_of_folder(state, "BetaCore")->key, ==, "beta");
	g_assert_null(wowam_state_owner_of_folder(state, "Blizzard_TimeManager"));

	wowam_state_remove(state, "alpha");
	g_assert_cmpuint(wowam_state_count(state), ==, 1);
	g_assert_null(wowam_state_lookup(state, "alpha"));
	g_assert_null(wowam_state_owner_of_folder(state, "AlphaCore"));

	/* Removing something absent is not an error. */
	wowam_state_remove(state, "alpha");
	g_assert_cmpuint(wowam_state_count(state), ==, 1);
}

/* Reinstalling replaces an entry rather than adding a second one. */
static void
test_state_put_replaces(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(WowamState) state = NULL;
	WowamAddon *addon;

	path = write_temp("_retail_.yaml", "");
	g_assert_cmpint(g_unlink(path), ==, 0);

	state = wowam_state_load(path, &error);
	g_assert_no_error(error);

	addon = make_addon("alpha", 10, 100);
	g_ptr_array_add(addon->folders, g_strdup("Old"));
	wowam_state_put(state, addon);

	addon = make_addon("alpha", 10, 200);
	g_ptr_array_add(addon->folders, g_strdup("New"));
	wowam_state_put(state, addon);

	g_assert_cmpuint(wowam_state_count(state), ==, 1);
	g_assert_cmpint(wowam_state_lookup(state, "alpha")->file_id, ==, 200);
	g_assert_null(wowam_state_owner_of_folder(state, "Old"));
	g_assert_nonnull(wowam_state_owner_of_folder(state, "New"));
}

/* A state file that does not exist yet loads as an empty one, which is what
 * makes the first install work without a special case. */
static void
test_state_missing_file(void)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(WowamState) state = NULL;

	state = wowam_state_load("/nonexistent/wowam/_retail_.yaml", &error);
	g_assert_no_error(error);
	g_assert_nonnull(state);
	g_assert_cmpuint(wowam_state_count(state), ==, 0);
}

/* A hand-edited file is a supported way to fix things, so the reader has to
 * cope with what a person would plausibly write. */
static void
test_state_reads_hand_written(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(WowamState) state = NULL;
	const WowamAddon *addon;

	path = write_temp("_retail_.yaml",
		"flavor: retail\n"
		"flavor_dir: _retail_\n"
		"game_version_type_id: 517\n"
		"host: local\n"
		"wow_path: /games/World of Warcraft\n"
		"addons:\n"
		"  details:\n"
		"    mod_id: 61284\n"
		"    name: Details! Damage Meter\n"
		"    slug: details\n"
		"    file_id: 123\n"
		"    adopted: true\n"
		"    folders:\n"
		"      - Details\n"
		"      - Details_Streamer\n");

	state = wowam_state_load(path, &error);
	g_assert_no_error(error);
	g_assert_cmpuint(wowam_state_count(state), ==, 1);

	addon = wowam_state_lookup(state, "details");
	g_assert_nonnull(addon);
	g_assert_cmpint(addon->mod_id, ==, 61284);
	g_assert_cmpstr(addon->name, ==, "Details! Damage Meter");
	g_assert_true(addon->adopted);
	g_assert_cmpuint(addon->folders->len, ==, 2);
	g_assert_cmpstr(g_ptr_array_index(addon->folders, 1), ==, "Details_Streamer");

	g_assert_cmpint(g_unlink(path), ==, 0);
}

static void
test_state_reads_empty_addons(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(WowamState) state = NULL;

	path = write_temp("_retail_.yaml",
		"flavor: retail\n"
		"flavor_dir: _retail_\n"
		"addons: {}\n");

	state = wowam_state_load(path, &error);
	g_assert_no_error(error);
	g_assert_cmpuint(wowam_state_count(state), ==, 0);

	g_assert_cmpint(g_unlink(path), ==, 0);
}

int
main(
    int     argc,
    char  **argv
){
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/config/scalars", test_config_reads_scalars);
	g_test_add_func("/config/missing-file", test_config_missing_file);
	g_test_add_func("/config/empty-value", test_config_empty_value);
	g_test_add_func("/config/broken-yaml", test_config_rejects_broken_yaml);
	g_test_add_func("/state/scoped-paths", test_state_paths_are_scoped);
	g_test_add_func("/state/round-trip", test_state_round_trip);
	g_test_add_func("/state/awkward-names", test_state_survives_awkward_names);
	g_test_add_func("/state/lookup-and-removal", test_state_lookup_and_removal);
	g_test_add_func("/state/put-replaces", test_state_put_replaces);
	g_test_add_func("/state/missing-file", test_state_missing_file);
	g_test_add_func("/state/hand-written", test_state_reads_hand_written);
	g_test_add_func("/state/empty-addons", test_state_reads_empty_addons);

	return g_test_run();
}
