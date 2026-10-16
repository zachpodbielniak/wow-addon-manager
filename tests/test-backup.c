/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* test-backup.c - GTest suite for addon archives */

/* The archive format's one load-bearing property is that everything lives
 * under a single prefix, because that is what makes extraction checkable.
 * These cases pin the prefix check, the compression detection that restore
 * depends on, and a full create-then-read round trip. */

#include "wowam.h"

#include <glib/gstdio.h>

#include <string.h>

typedef struct {
	gchar  *root;           /* throwaway directory holding everything */
	gchar  *addons_dir;
	gchar  *work_dir;
	gchar  *state_path;
} Fixture;

static void
fixture_set_up(
    Fixture        *fixture,
    gconstpointer   data
){
	g_autoptr(GError) error = NULL;
	static const gchar *folders[] = { "DBM-Core", "Details", NULL };
	gsize i;

	(void)data;

	fixture->root = g_dir_make_tmp("wowam-backup-XXXXXX", &error);
	g_assert_no_error(error);

	fixture->addons_dir = g_build_filename(fixture->root, "_retail_",
	                                       "Interface", "AddOns", NULL);
	fixture->work_dir = g_build_filename(fixture->root, "work", NULL);
	fixture->state_path = g_build_filename(fixture->root, "state.yaml", NULL);

	g_assert_cmpint(g_mkdir_with_parents(fixture->addons_dir, 0755), ==, 0);
	g_assert_cmpint(g_mkdir_with_parents(fixture->work_dir, 0755), ==, 0);

	for (i = 0; NULL != folders[i]; i++) {
		g_autofree gchar *folder = NULL;
		g_autofree gchar *toc = NULL;

		folder = g_build_filename(fixture->addons_dir, folders[i], NULL);
		g_assert_cmpint(g_mkdir_with_parents(folder, 0755), ==, 0);

		toc = g_build_filename(folder, "file.toc", NULL);
		g_file_set_contents(toc, "## Interface: 110007\n", -1, &error);
		g_assert_no_error(error);
	}

	g_file_set_contents(fixture->state_path,
	                    "flavor: retail\naddons: {}\n", -1, &error);
	g_assert_no_error(error);
}

static void
fixture_tear_down(
    Fixture        *fixture,
    gconstpointer   data
){
	const gchar *argv[] = { "rm", "-rf", "--", NULL, NULL };

	(void)data;

	argv[3] = fixture->root;
	(void)g_spawn_sync(NULL, (gchar **)argv, NULL,
	                   G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL
	                   | G_SPAWN_STDERR_TO_DEV_NULL,
	                   NULL, NULL, NULL, NULL, NULL, NULL);

	g_free(fixture->root);
	g_free(fixture->addons_dir);
	g_free(fixture->work_dir);
	g_free(fixture->state_path);
}

static WowamBackupManifest *
sample_manifest(void)
{
	WowamBackupManifest *manifest;

	manifest = g_new0(WowamBackupManifest, 1);
	manifest->wowam_version = g_strdup("0.2.0");
	manifest->created = g_strdup("2026-10-16T00:00:00Z");
	manifest->host = g_strdup("mob-zach");
	manifest->flavor = g_strdup("retail");
	manifest->flavor_directory = g_strdup("_retail_");
	manifest->wow_path = g_strdup("/games/Program Files (x86)/World of Warcraft");
	manifest->game_version_type_id = 517;
	manifest->addon_folders = 2;
	return manifest;
}

/* The extension decides how a new archive is written. */
static void
test_compression_flag_from_extension(void)
{
	g_assert_cmpstr(wowam_backup_compression_flag("b.tar"), ==, "");
	g_assert_cmpstr(wowam_backup_compression_flag("b.tar.gz"), ==, "--gzip");
	g_assert_cmpstr(wowam_backup_compression_flag("b.tgz"), ==, "--gzip");
	g_assert_cmpstr(wowam_backup_compression_flag("b.tar.zst"), ==, "--zstd");
	g_assert_cmpstr(wowam_backup_compression_flag("b.tar.xz"), ==, "--xz");
	g_assert_cmpstr(wowam_backup_compression_flag("b.tar.bz2"), ==, "--bzip2");

	/* Anything else is refused rather than guessed at. */
	g_assert_null(wowam_backup_compression_flag("backup.zip"));
	g_assert_null(wowam_backup_compression_flag("backup"));

	g_assert_cmpstr(wowam_backup_compression_command("b.tar.zst"), ==, "zstd");
	g_assert_null(wowam_backup_compression_command("b.tar"));
}

static void
test_default_name(void)
{
	g_autofree gchar *named = wowam_backup_default_name("mob-zach", "_retail_");
	g_autofree gchar *anonymous = wowam_backup_default_name(NULL, "_retail_");

	g_assert_true(g_str_has_prefix(named, "wowam-mob-zach-_retail_-"));
	g_assert_true(g_str_has_suffix(named, ".tar.zst"));
	g_assert_true(g_str_has_prefix(anonymous, "wowam-local-_retail_-"));
}

/* Restore detects compression from the bytes, not the name, because tar
 * cannot sniff the pipe it is given and because a .tar may well be gzip. */
static void
test_compression_detected_from_content(void)
{
	g_autoptr(GError) error = NULL;
	g_autofree gchar *directory = NULL;
	gsize i;
	static const struct {
		const gchar    *name;
		const gchar     magic[6];
		gsize           length;
		const gchar    *expected;
	} cases[] = {
		{ "misnamed.tar", { 0x1f, 0x8b }, 2, "--gzip" },
		{ "a.bin", { 0x28, 0xb5, 0x2f, 0xfd }, 4, "--zstd" },
		{ "b.bin", { 0xfd, 0x37, 0x7a, 0x58, 0x5a, 0x00 }, 6, "--xz" },
		{ "c.bin", { 0x42, 0x5a, 0x68 }, 3, "--bzip2" },
		{ "plain.tar.gz", { 'h', 'e', 'l', 'l', 'o', '!' }, 6, "" }
	};

	directory = g_dir_make_tmp("wowam-magic-XXXXXX", &error);
	g_assert_no_error(error);

	for (i = 0; i < G_N_ELEMENTS(cases); i++) {
		g_autofree gchar *path = g_build_filename(directory, cases[i].name, NULL);

		g_file_set_contents(path, cases[i].magic, (gssize)cases[i].length, &error);
		g_assert_no_error(error);
		g_assert_cmpstr(wowam_backup_detect_compression(path), ==,
		                cases[i].expected);
		g_assert_cmpint(g_unlink(path), ==, 0);
	}

	g_assert_null(wowam_backup_detect_compression("/nonexistent/wowam.tar"));
}

/* Create, then read back: the prefix layout, the manifest and the folder
 * list all have to survive the round trip. */
static void
test_round_trip(
    Fixture        *fixture,
    gconstpointer   data
){
	g_autoptr(GError) error = NULL;
	g_autoptr(WowamFs) fs = NULL;
	g_autoptr(WowamBackupManifest) manifest = NULL;
	g_autoptr(WowamBackupManifest) read_back = NULL;
	g_autoptr(GPtrArray) members = NULL;
	g_autoptr(GPtrArray) folders = NULL;
	g_autofree gchar *archive = NULL;
	g_autofree gchar *restored_state = NULL;
	g_autofree gchar *contents = NULL;
	gboolean saw_manifest = FALSE;
	gboolean saw_state = FALSE;
	guint i;

	(void)data;

	fs = wowam_fs_new(NULL, fixture->work_dir, &error);
	g_assert_no_error(error);

	archive = g_build_filename(fixture->root, "backup.tar.zst", NULL);
	manifest = sample_manifest();

	g_assert_true(wowam_backup_create(fs, fixture->addons_dir, manifest,
	                                  fixture->state_path, fixture->work_dir,
	                                  archive, &error));
	g_assert_no_error(error);
	g_assert_true(g_file_test(archive, G_FILE_TEST_IS_REGULAR));

	/* Written as zstd even though tar was told via a flag, so detection has
	 * to agree with what was produced. */
	g_assert_cmpstr(wowam_backup_detect_compression(archive), ==, "--zstd");

	members = wowam_backup_list(archive, &error);
	g_assert_no_error(error);

	for (i = 0; i < members->len; i++) {
		const gchar *name = g_ptr_array_index(members, i);

		g_assert_true(g_str_has_prefix(name, WOWAM_BACKUP_PREFIX));

		if (0 == g_strcmp0(name, WOWAM_BACKUP_MANIFEST)) {
			saw_manifest = TRUE;
		} else if (0 == g_strcmp0(name, WOWAM_BACKUP_STATE)) {
			saw_state = TRUE;
		}
	}

	g_assert_true(saw_manifest);
	g_assert_true(saw_state);

	folders = wowam_backup_addon_folders(archive, &error);
	g_assert_no_error(error);
	g_assert_cmpuint(folders->len, ==, 2);
	g_assert_cmpstr(g_ptr_array_index(folders, 0), ==, "DBM-Core");
	g_assert_cmpstr(g_ptr_array_index(folders, 1), ==, "Details");

	read_back = wowam_backup_read_manifest(archive, fixture->work_dir, &error);
	g_assert_no_error(error);
	g_assert_cmpstr(read_back->host, ==, "mob-zach");
	g_assert_cmpstr(read_back->flavor, ==, "retail");
	g_assert_cmpstr(read_back->flavor_directory, ==, "_retail_");
	g_assert_cmpint(read_back->game_version_type_id, ==, 517);
	g_assert_cmpint(read_back->addon_folders, ==, 2);

	/* A Proton prefix has spaces and parentheses in it, so the manifest has
	 * to quote the path and the reader has to give it back intact. */
	g_assert_cmpstr(read_back->wow_path, ==,
	                "/games/Program Files (x86)/World of Warcraft");

	restored_state = g_build_filename(fixture->root, "out", "state.yaml", NULL);
	g_assert_true(wowam_backup_extract_state(archive, restored_state, &error));
	g_assert_no_error(error);
	g_file_get_contents(restored_state, &contents, NULL, &error);
	g_assert_no_error(error);
	g_assert_cmpstr(contents, ==, "flavor: retail\naddons: {}\n");
}

/* An archive with no state file is normal, and must not leave a stub behind:
 * an empty state file reads back as "nothing is managed". */
static void
test_absent_state_leaves_no_stub(
    Fixture        *fixture,
    gconstpointer   data
){
	g_autoptr(GError) error = NULL;
	g_autoptr(WowamFs) fs = NULL;
	g_autoptr(WowamBackupManifest) manifest = NULL;
	g_autofree gchar *archive = NULL;
	g_autofree gchar *target = NULL;

	(void)data;

	fs = wowam_fs_new(NULL, fixture->work_dir, &error);
	g_assert_no_error(error);

	archive = g_build_filename(fixture->root, "nostate.tar", NULL);
	manifest = sample_manifest();

	g_assert_true(wowam_backup_create(fs, fixture->addons_dir, manifest, NULL,
	                                  fixture->work_dir, archive, &error));
	g_assert_no_error(error);

	target = g_build_filename(fixture->root, "out", "state.yaml", NULL);
	g_assert_false(wowam_backup_extract_state(archive, target, &error));
	g_assert_no_error(error);
	g_assert_false(g_file_test(target, G_FILE_TEST_EXISTS));
}

static void
test_unsupported_extension_is_refused(
    Fixture        *fixture,
    gconstpointer   data
){
	g_autoptr(GError) error = NULL;
	g_autoptr(WowamFs) fs = NULL;
	g_autoptr(WowamBackupManifest) manifest = NULL;
	g_autofree gchar *archive = NULL;

	(void)data;

	fs = wowam_fs_new(NULL, fixture->work_dir, &error);
	g_assert_no_error(error);

	archive = g_build_filename(fixture->root, "backup.zip", NULL);
	manifest = sample_manifest();

	g_assert_false(wowam_backup_create(fs, fixture->addons_dir, manifest, NULL,
	                                   fixture->work_dir, archive, &error));
	g_assert_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE);
	g_assert_false(g_file_test(archive, G_FILE_TEST_EXISTS));
}

/* Builds a tar holding one member with the given name, bypassing
 * wowam_backup_create so that unsafe layouts can be constructed. */
static gchar *
write_hostile_archive(
    const gchar    *root,
    const gchar    *member
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *staging = NULL;
	g_autofree gchar *full = NULL;
	g_autofree gchar *parent = NULL;
	gchar *archive;
	const gchar *argv[] = {
		"tar", "--create", "--file", NULL, "--directory", NULL,
		NULL, NULL, NULL
	};
	g_autofree gchar *transform = NULL;
	gint status = -1;

	staging = g_build_filename(root, "hostile", NULL);
	full = g_build_filename(staging, "payload", NULL);
	parent = g_path_get_dirname(full);
	g_assert_cmpint(g_mkdir_with_parents(parent, 0755), ==, 0);
	g_file_set_contents(full, "nope\n", -1, &error);
	g_assert_no_error(error);

	archive = g_build_filename(root, "hostile.tar", NULL);
	transform = g_strdup_printf("--transform=s,^payload,%s,", member);

	argv[3] = archive;
	argv[5] = staging;
	argv[6] = transform;
	argv[7] = "payload";

	g_assert_true(g_spawn_sync(NULL, (gchar **)argv, NULL,
	                           G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL
	                           | G_SPAWN_STDERR_TO_DEV_NULL,
	                           NULL, NULL, NULL, NULL, &status, NULL));
	g_assert_cmpint(status, ==, 0);

	return archive;
}

/* Nothing outside the one prefix may be listed, let alone extracted.  Each
 * shape is refused by wowam_backup_list, which every caller goes through
 * before writing anything. */
static void
test_unsafe_members_are_refused(
    Fixture        *fixture,
    gconstpointer   data
){
	static const gchar *members[] = {
		"../escaped.lua",
		"wowam-backup/../escaped.lua",
		"elsewhere/addon.lua",
		"AddOns/addon.lua",
		NULL
	};
	gsize i;

	(void)data;

	for (i = 0; NULL != members[i]; i++) {
		g_autoptr(GError) error = NULL;
		g_autofree gchar *archive = NULL;
		g_autoptr(GPtrArray) listed = NULL;

		archive = write_hostile_archive(fixture->root, members[i]);
		listed = wowam_backup_list(archive, &error);

		g_assert_null(listed);
		g_assert_error(error, WOWAM_ERROR, WOWAM_ERROR_ARCHIVE);
		g_assert_cmpint(g_unlink(archive), ==, 0);
	}
}

static void
test_rubbish_is_not_an_archive(
    Fixture        *fixture,
    gconstpointer   data
){
	g_autoptr(GError) error = NULL;
	g_autofree gchar *path = NULL;
	g_autoptr(GPtrArray) listed = NULL;
	g_autoptr(WowamBackupManifest) manifest = NULL;

	(void)data;

	path = g_build_filename(fixture->root, "rubbish.tar", NULL);
	g_file_set_contents(path, "this is not a tar archive at all", -1, &error);
	g_assert_no_error(error);

	listed = wowam_backup_list(path, &error);
	g_assert_null(listed);
	g_assert_nonnull(error);
	g_clear_error(&error);

	manifest = wowam_backup_read_manifest(path, fixture->work_dir, &error);
	g_assert_null(manifest);
	g_assert_nonnull(error);
}

int
main(
    int     argc,
    char  **argv
){
	g_test_init(&argc, &argv, NULL);

	g_test_add_func("/backup/compression-flag",
	                test_compression_flag_from_extension);
	g_test_add_func("/backup/default-name", test_default_name);
	g_test_add_func("/backup/detect-compression",
	                test_compression_detected_from_content);

	g_test_add("/backup/round-trip", Fixture, NULL,
	           fixture_set_up, test_round_trip, fixture_tear_down);
	g_test_add("/backup/absent-state", Fixture, NULL,
	           fixture_set_up, test_absent_state_leaves_no_stub, fixture_tear_down);
	g_test_add("/backup/unsupported-extension", Fixture, NULL,
	           fixture_set_up, test_unsupported_extension_is_refused,
	           fixture_tear_down);
	g_test_add("/backup/unsafe-members", Fixture, NULL,
	           fixture_set_up, test_unsafe_members_are_refused, fixture_tear_down);
	g_test_add("/backup/rubbish", Fixture, NULL,
	           fixture_set_up, test_rubbish_is_not_an_archive, fixture_tear_down);

	return g_test_run();
}
