/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-backup.c - addon archives for backup, restore and sync */

/* An archive is a tar with one top-level directory:
 *
 *   wowam-backup/manifest.yaml     what this is a backup of
 *   wowam-backup/state.yaml        the wowam state, when there was one
 *   wowam-backup/AddOns/...        the addon folders
 *
 * The single prefix is what makes extraction checkable: every member must
 * live under it, so one test rejects absolute paths, traversal and anything
 * else that would land outside the AddOns directory.
 *
 * tar does the work rather than a library.  It is on both sides already, it
 * handles the compressors, and GNU tar auto-detects compression on read - so
 * restore accepts .tar, .tar.gz, .tar.zst, .tar.xz and .tar.bz2 without
 * being told which it got.  Compression on write happens on the machine that
 * holds the addons, so only compressed bytes cross the network.
 */

#include "wowam.h"

#include <gio/gio.h>
#include <glib/gstdio.h>

#include <string.h>

typedef struct {
	const gchar    *suffix;
	const gchar    *flag;
	const gchar    *command;
} Compression;

/* Longest suffixes first: ".tar.gz" has to win over ".gz" never matching and
 * ".tgz" has to be seen at all. */
static const Compression compressions[] = {
	{ ".tar.gz",  "--gzip",  "gzip" },
	{ ".tgz",     "--gzip",  "gzip" },
	{ ".tar.zst", "--zstd",  "zstd" },
	{ ".tzst",    "--zstd",  "zstd" },
	{ ".tar.xz",  "--xz",    "xz" },
	{ ".txz",     "--xz",    "xz" },
	{ ".tar.bz2", "--bzip2", "bzip2" },
	{ ".tbz2",    "--bzip2", "bzip2" },
	{ ".tar",     "",        NULL },
	{ NULL,       NULL,      NULL }
};

void
wowam_backup_manifest_free(
    WowamBackupManifest    *manifest
){
	if (NULL == manifest) {
		return;
	}

	g_free(manifest->wowam_version);
	g_free(manifest->created);
	g_free(manifest->host);
	g_free(manifest->flavor);
	g_free(manifest->flavor_directory);
	g_free(manifest->wow_path);
	g_free(manifest);
}

static const Compression *
lookup_compression(
    const gchar    *path
){
	gsize i;

	if (NULL == path) {
		return NULL;
	}

	for (i = 0; NULL != compressions[i].suffix; i++) {
		if (g_str_has_suffix(path, compressions[i].suffix)) {
			return &compressions[i];
		}
	}

	return NULL;
}

const gchar *
wowam_backup_compression_flag(
    const gchar    *path
){
	const Compression *compression = lookup_compression(path);

	return (NULL != compression) ? compression->flag : NULL;
}

const gchar *
wowam_backup_compression_command(
    const gchar    *path
){
	const Compression *compression = lookup_compression(path);

	return (NULL != compression) ? compression->command : NULL;
}

typedef struct {
	const guchar   *magic;
	gsize           length;
	const gchar    *flag;
} Signature;

const gchar *
wowam_backup_detect_compression(
    const gchar    *archive
){
	static const guchar gzip_magic[]  = { 0x1f, 0x8b };
	static const guchar zstd_magic[]  = { 0x28, 0xb5, 0x2f, 0xfd };
	static const guchar xz_magic[]    = { 0xfd, 0x37, 0x7a, 0x58, 0x5a, 0x00 };
	static const guchar bzip2_magic[] = { 0x42, 0x5a, 0x68 };
	static const Signature signatures[] = {
		{ gzip_magic,  sizeof(gzip_magic),  "--gzip" },
		{ zstd_magic,  sizeof(zstd_magic),  "--zstd" },
		{ xz_magic,    sizeof(xz_magic),    "--xz" },
		{ bzip2_magic, sizeof(bzip2_magic), "--bzip2" },
		{ NULL,        0,                   NULL }
	};
	guchar header[8];
	gsize read_bytes;
	gsize i;
	FILE *handle;

	g_return_val_if_fail(archive != NULL, NULL);

	handle = g_fopen(archive, "rb");
	if (NULL == handle) {
		return NULL;
	}

	read_bytes = fread(header, 1, sizeof(header), handle);
	(void)fclose(handle);

	for (i = 0; NULL != signatures[i].magic; i++) {
		if (read_bytes >= signatures[i].length
		    && 0 == memcmp(header, signatures[i].magic, signatures[i].length)) {
			return signatures[i].flag;
		}
	}

	/* Anything else is treated as an uncompressed tar; tar itself will
	 * reject it if it is not one. */
	return "";
}

gchar *
wowam_backup_default_name(
    const gchar    *host,
    const gchar    *flavor_directory
){
	g_autoptr(GDateTime) now = NULL;
	g_autofree gchar *stamp = NULL;

	now = g_date_time_new_now_local();
	stamp = g_date_time_format(now, "%Y%m%dT%H%M%S");

	return g_strdup_printf("wowam-%s-%s-%s.tar.zst",
	                       (NULL != host && '\0' != host[0]) ? host : "local",
	                       (NULL != flavor_directory) ? flavor_directory : "unknown",
	                       stamp);
}

/* Serialises the manifest.  Written by hand rather than through a YAML
 * emitter because the shape is fixed and this keeps it readable inside the
 * archive, where somebody may well look at it with tar -xO. */
static gboolean
write_manifest(
    const WowamBackupManifest  *manifest,
    const gchar                *path,
    GError                    **error
){
	g_autoptr(GString) out = NULL;

	out = g_string_new("# Written by wowam backup.  Describes what this "
	                   "archive is a backup of.\n");
	g_string_append_printf(out, "wowam_version: %s\n",
	                       (NULL != manifest->wowam_version)
	                       	? manifest->wowam_version : "unknown");
	g_string_append_printf(out, "created: %s\n",
	                       (NULL != manifest->created) ? manifest->created : "");
	g_string_append_printf(out, "host: %s\n",
	                       (NULL != manifest->host && '\0' != manifest->host[0])
	                       	? manifest->host : "local");
	g_string_append_printf(out, "flavor: %s\n",
	                       (NULL != manifest->flavor) ? manifest->flavor : "");
	g_string_append_printf(out, "flavor_dir: %s\n",
	                       (NULL != manifest->flavor_directory)
	                       	? manifest->flavor_directory : "");
	g_string_append_printf(out, "game_version_type_id: %d\n",
	                       manifest->game_version_type_id);
	g_string_append_printf(out, "addon_folders: %d\n", manifest->addon_folders);

	/* Quoted: a Proton prefix contains spaces and parentheses. */
	g_string_append_printf(out, "wow_path: \"%s\"\n",
	                       (NULL != manifest->wow_path) ? manifest->wow_path : "");

	return g_file_set_contents(path, out->str, (gssize)out->len, error);
}

gboolean
wowam_backup_create(
    WowamFs                    *fs,
    const gchar                *addons_dir,
    const WowamBackupManifest  *manifest,
    const gchar                *state_path,
    const gchar                *work_dir,
    const gchar                *output,
    GError                    **error
){
	g_autofree gchar *meta_root = NULL;
	g_autofree gchar *meta_dir = NULL;
	g_autofree gchar *manifest_path = NULL;
	g_autofree gchar *parent = NULL;
	g_autofree gchar *transform = NULL;
	g_autofree gchar *remote_meta = NULL;
	g_autoptr(GPtrArray) argv = NULL;
	const gchar *flag;
	const gchar *compressor;
	gboolean with_state = FALSE;

	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(addons_dir != NULL, FALSE);
	g_return_val_if_fail(manifest != NULL, FALSE);
	g_return_val_if_fail(work_dir != NULL, FALSE);
	g_return_val_if_fail(output != NULL, FALSE);

	flag = wowam_backup_compression_flag(output);
	if (NULL == flag) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_USAGE,
		            "unsupported archive extension: %s\n"
		            "use .tar, .tar.gz, .tar.zst, .tar.xz or .tar.bz2", output);
		return FALSE;
	}

	/* The compressing happens where the addons are, so that is the machine
	 * that needs the tool. */
	compressor = wowam_backup_compression_command(output);
	if (NULL != compressor && !wowam_fs_have_command(fs, compressor)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "%s is not available%s%s, which %s needs",
		            compressor,
		            wowam_fs_is_remote(fs) ? " on " : "",
		            wowam_fs_is_remote(fs) ? wowam_fs_host(fs) : "",
		            output);
		return FALSE;
	}

	if (!wowam_fs_have_command(fs, "tar")) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "tar is not available%s%s",
		            wowam_fs_is_remote(fs) ? " on " : "",
		            wowam_fs_is_remote(fs) ? wowam_fs_host(fs) : "");
		return FALSE;
	}

	/* Assemble the metadata locally, then put it wherever tar will run. */
	meta_root = g_build_filename(work_dir, "meta", NULL);
	meta_dir = g_build_filename(meta_root, WOWAM_BACKUP_PREFIX, NULL);
	if (0 != g_mkdir_with_parents(meta_dir, 0755)) {
		g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
		            "could not create %s", meta_dir);
		return FALSE;
	}

	manifest_path = g_build_filename(meta_dir, "manifest.yaml", NULL);
	if (!write_manifest(manifest, manifest_path, error)) {
		return FALSE;
	}

	if (NULL != state_path && g_file_test(state_path, G_FILE_TEST_IS_REGULAR)) {
		g_autofree gchar *target = NULL;
		g_autoptr(GFile) source = NULL;
		g_autoptr(GFile) destination = NULL;

		target = g_build_filename(meta_dir, "state.yaml", NULL);
		source = g_file_new_for_path(state_path);
		destination = g_file_new_for_path(target);

		if (!g_file_copy(source, destination, G_FILE_COPY_OVERWRITE,
		                 NULL, NULL, NULL, error)) {
			return FALSE;
		}

		with_state = TRUE;
	}

	/* tar runs where the addons are, so for a remote installation the
	 * metadata has to be staged there too. */
	if (wowam_fs_is_remote(fs)) {
		g_autofree gchar *remote_prefix = NULL;
		g_autofree gchar *remote_manifest = NULL;

		remote_meta = wowam_fs_remote_path(fs, "meta");
		remote_prefix = g_build_filename(remote_meta, WOWAM_BACKUP_PREFIX, NULL);

		if (!wowam_fs_make_directory(fs, remote_prefix, error)) {
			return FALSE;
		}

		remote_manifest = g_build_filename(remote_prefix, "manifest.yaml", NULL);
		if (!wowam_fs_write_file(fs, manifest_path, remote_manifest, error)) {
			return FALSE;
		}

		if (with_state) {
			g_autofree gchar *local_state = NULL;
			g_autofree gchar *remote_state = NULL;

			local_state = g_build_filename(meta_dir, "state.yaml", NULL);
			remote_state = g_build_filename(remote_prefix, "state.yaml", NULL);

			if (!wowam_fs_write_file(fs, local_state, remote_state, error)) {
				return FALSE;
			}
		}
	}

	/* AddOns is archived from its parent so the member paths start at
	 * "AddOns", which --transform then rewrites under the prefix. */
	parent = g_path_get_dirname(addons_dir);
	transform = g_strdup_printf("s,^AddOns,%s/AddOns,", WOWAM_BACKUP_PREFIX);

	argv = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(argv, g_strdup("tar"));
	g_ptr_array_add(argv, g_strdup("--create"));
	g_ptr_array_add(argv, g_strdup("--file"));
	g_ptr_array_add(argv, g_strdup("-"));

	if ('\0' != flag[0]) {
		g_ptr_array_add(argv, g_strdup(flag));
	}

	/* Metadata first, so a reader hits the manifest before the payload. */
	g_ptr_array_add(argv, g_strdup("--directory"));
	g_ptr_array_add(argv, g_strdup(wowam_fs_is_remote(fs) ? remote_meta : meta_root));
	g_ptr_array_add(argv, g_strdup(WOWAM_BACKUP_PREFIX));

	g_ptr_array_add(argv, g_strdup("--directory"));
	g_ptr_array_add(argv, g_strdup(parent));
	g_ptr_array_add(argv, g_strdup_printf("--transform=%s", transform));
	g_ptr_array_add(argv, g_strdup("AddOns"));
	g_ptr_array_add(argv, NULL);

	return wowam_fs_run_to_file(fs, (const gchar * const *)argv->pdata,
	                            output, error);
}

/* TRUE when a member would be written outside the archive's one prefix. */
static gboolean
member_escapes(
    const gchar    *name
){
	if ('\0' == name[0]) {
		return TRUE;
	}

	if ('/' == name[0] || NULL != strstr(name, "..")) {
		return TRUE;
	}

	if (g_str_has_prefix(name, WOWAM_BACKUP_PREFIX "/")) {
		return FALSE;
	}

	/* tar lists the prefix directory itself as "wowam-backup/". */
	if (0 == g_strcmp0(name, WOWAM_BACKUP_PREFIX)
	    || 0 == g_strcmp0(name, WOWAM_BACKUP_PREFIX "/")) {
		return FALSE;
	}

	return TRUE;
}

/* Runs a local tar and splits its output into lines. */
static GPtrArray *
tar_lines(
    const gchar * const    *argv,
    GError                **error
){
	g_autoptr(GSubprocessLauncher) launcher = NULL;
	g_autoptr(GSubprocess) process = NULL;
	g_autofree gchar *captured = NULL;
	g_auto(GStrv) parts = NULL;
	GPtrArray *lines;
	gsize i;

	launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE
	                                     | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
	g_subprocess_launcher_set_stdin_file_path(launcher, "/dev/null");

	process = g_subprocess_launcher_spawnv(launcher, argv, error);
	if (NULL == process) {
		return NULL;
	}

	if (!g_subprocess_communicate_utf8(process, NULL, NULL, &captured, NULL, error)) {
		return NULL;
	}

	if (!g_subprocess_get_if_exited(process)
	    || 0 != g_subprocess_get_exit_status(process)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_ARCHIVE,
		            "could not read the archive; is it a tar file?");
		return NULL;
	}

	lines = g_ptr_array_new_with_free_func(g_free);
	parts = g_strsplit((NULL != captured) ? captured : "", "\n", -1);

	for (i = 0; NULL != parts[i]; i++) {
		if ('\0' != parts[i][0]) {
			g_ptr_array_add(lines, g_strdup(parts[i]));
		}
	}

	return lines;
}

GPtrArray *
wowam_backup_list(
    const gchar    *archive,
    GError        **error
){
	const gchar *argv[] = { "tar", "--list", "--file", NULL, NULL, NULL };
	g_autoptr(GPtrArray) members = NULL;
	const gchar *flag;
	guint i;

	g_return_val_if_fail(archive != NULL, NULL);

	flag = wowam_backup_detect_compression(archive);
	if (NULL == flag) {
		g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT,
		            "could not read %s", archive);
		return NULL;
	}

	argv[3] = archive;

	if ('\0' != flag[0]) {
		argv[4] = flag;
	}
	members = tar_lines(argv, error);
	if (NULL == members) {
		return NULL;
	}

	if (0 == members->len) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_ARCHIVE,
		            "%s is empty", archive);
		return NULL;
	}

	/* Checked before anything is written, and checked here rather than
	 * trusting tar's own protections. */
	for (i = 0; i < members->len; i++) {
		const gchar *name = g_ptr_array_index(members, i);

		if (member_escapes(name)) {
			g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_ARCHIVE,
			            "refusing archive with unsafe path: %s", name);
			return NULL;
		}
	}

	return g_steal_pointer(&members);
}

GPtrArray *
wowam_backup_addon_folders(
    const gchar    *archive,
    GError        **error
){
	g_autoptr(GPtrArray) members = NULL;
	g_autoptr(GHashTable) seen = NULL;
	GPtrArray *folders;
	const gchar *prefix = WOWAM_BACKUP_ADDONS "/";
	guint i;

	members = wowam_backup_list(archive, error);
	if (NULL == members) {
		return NULL;
	}

	seen = g_hash_table_new(g_str_hash, g_str_equal);
	folders = g_ptr_array_new_with_free_func(g_free);

	for (i = 0; i < members->len; i++) {
		const gchar *name = g_ptr_array_index(members, i);
		const gchar *rest;
		const gchar *slash;
		g_autofree gchar *folder = NULL;

		if (!g_str_has_prefix(name, prefix)) {
			continue;
		}

		rest = name + strlen(prefix);
		if ('\0' == rest[0]) {
			continue;
		}

		slash = strchr(rest, '/');
		folder = (NULL != slash)
			? g_strndup(rest, (gsize)(slash - rest))
			: g_strdup(rest);

		if ('\0' == folder[0] || g_hash_table_contains(seen, folder)) {
			continue;
		}

		g_ptr_array_add(folders, g_strdup(folder));
		g_hash_table_add(seen, g_ptr_array_index(folders, folders->len - 1));
	}

	g_ptr_array_sort_values(folders, (GCompareFunc)g_strcmp0);
	return folders;
}

/* Extracts one named member to a local path. */
static gboolean
extract_member(
    const gchar    *archive,
    const gchar    *member,
    const gchar    *destination,
    GError        **error
){
	const gchar *argv[] = {
		"tar", "--extract", "--file", NULL, "--to-stdout", NULL, NULL, NULL
	};
	g_autoptr(GSubprocessLauncher) launcher = NULL;
	g_autoptr(GSubprocess) process = NULL;
	const gchar *flag;

	flag = wowam_backup_detect_compression(archive);
	if (NULL == flag) {
		g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT,
		            "could not read %s", archive);
		return FALSE;
	}

	argv[3] = archive;
	argv[5] = member;

	if ('\0' != flag[0]) {
		argv[6] = flag;
	}

	launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDERR_SILENCE);
	g_subprocess_launcher_set_stdin_file_path(launcher, "/dev/null");
	g_subprocess_launcher_set_stdout_file_path(launcher, destination);

	process = g_subprocess_launcher_spawnv(launcher, argv, error);
	if (NULL == process) {
		return FALSE;
	}

	/* A missing member is not an error here: an archive need not carry a
	 * state file, and the caller distinguishes the cases. */
	if (!g_subprocess_wait(process, NULL, error)) {
		(void)g_unlink(destination);
		return FALSE;
	}

	if (!g_subprocess_get_if_exited(process)
	    || 0 != g_subprocess_get_exit_status(process)) {
		/* The redirection created the file before tar ran, so a failed
		 * extraction has to take it away again.  Leaving an empty state file
		 * behind would read back as "nothing is managed". */
		(void)g_unlink(destination);
		return FALSE;
	}

	return TRUE;
}

WowamBackupManifest *
wowam_backup_read_manifest(
    const gchar    *archive,
    const gchar    *work_dir,
    GError        **error
){
	g_autoptr(WowamBackupManifest) manifest = NULL;
	g_autoptr(WowamConfig) config = NULL;
	g_autofree gchar *path = NULL;
	const gchar *value;

	g_return_val_if_fail(archive != NULL, NULL);
	g_return_val_if_fail(work_dir != NULL, NULL);

	path = g_build_filename(work_dir, "manifest.yaml", NULL);

	if (!extract_member(archive, WOWAM_BACKUP_MANIFEST, path, error)) {
		if (NULL != error && NULL != *error) {
			return NULL;
		}

		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_ARCHIVE,
		            "%s has no %s; it was not written by wowam backup",
		            archive, WOWAM_BACKUP_MANIFEST);
		return NULL;
	}

	/* The manifest is a flat mapping, which is exactly what the
	 * configuration reader already handles. */
	config = wowam_config_load(path, error);
	if (NULL == config) {
		return NULL;
	}

	manifest = g_new0(WowamBackupManifest, 1);
	manifest->wowam_version = g_strdup(wowam_config_get(config, "wowam_version"));
	manifest->created = g_strdup(wowam_config_get(config, "created"));
	manifest->host = g_strdup(wowam_config_get(config, "host"));
	manifest->flavor = g_strdup(wowam_config_get(config, "flavor"));
	manifest->flavor_directory = g_strdup(wowam_config_get(config, "flavor_dir"));
	manifest->wow_path = g_strdup(wowam_config_get(config, "wow_path"));

	value = wowam_config_get(config, "game_version_type_id");
	manifest->game_version_type_id = (NULL != value)
		? (gint)g_ascii_strtoll(value, NULL, 10)
		: 0;

	value = wowam_config_get(config, "addon_folders");
	manifest->addon_folders = (NULL != value)
		? (gint)g_ascii_strtoll(value, NULL, 10)
		: 0;

	return g_steal_pointer(&manifest);
}

gboolean
wowam_backup_extract_state(
    const gchar    *archive,
    const gchar    *destination,
    GError        **error
){
	g_autofree gchar *parent = NULL;
	g_autofree gchar *staged = NULL;

	g_return_val_if_fail(archive != NULL, FALSE);
	g_return_val_if_fail(destination != NULL, FALSE);

	parent = g_path_get_dirname(destination);
	if (0 != g_mkdir_with_parents(parent, 0755)) {
		g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
		            "could not create %s", parent);
		return FALSE;
	}

	/* Extract beside the target and move it into place only once it is known
	 * good, so a failure cannot replace a working state file with a stub. */
	staged = g_strconcat(destination, ".incoming", NULL);

	if (!extract_member(archive, WOWAM_BACKUP_STATE, staged, error)) {
		return FALSE;
	}

	{
		g_autoptr(GFile) source = g_file_new_for_path(staged);
		g_autoptr(GFile) target = g_file_new_for_path(destination);
		g_autoptr(GFileInfo) info = NULL;

		info = g_file_query_info(source, G_FILE_ATTRIBUTE_STANDARD_SIZE,
		                         G_FILE_QUERY_INFO_NONE, NULL, NULL);

		if (NULL == info || 0 == g_file_info_get_size(info)) {
			(void)g_unlink(staged);
			return FALSE;
		}

		if (!g_file_move(source, target, G_FILE_COPY_OVERWRITE,
		                 NULL, NULL, NULL, error)) {
			(void)g_unlink(staged);
			return FALSE;
		}
	}

	return TRUE;
}

gboolean
wowam_backup_extract_addons(
    WowamFs        *fs,
    const gchar    *archive,
    const gchar    *addons_dir,
    GError        **error
){
	g_autoptr(GPtrArray) argv = NULL;
	const gchar *flag;
	const gchar *compressor;

	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(archive != NULL, FALSE);
	g_return_val_if_fail(addons_dir != NULL, FALSE);

	if (!wowam_fs_have_command(fs, "tar")) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "tar is not available%s%s",
		            wowam_fs_is_remote(fs) ? " on " : "",
		            wowam_fs_is_remote(fs) ? wowam_fs_host(fs) : "");
		return FALSE;
	}

	flag = wowam_backup_detect_compression(archive);
	if (NULL == flag) {
		g_set_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT,
		            "could not read %s", archive);
		return FALSE;
	}

	/* The decompressing happens where the archive is extracted. */
	compressor = NULL;
	if (0 == g_strcmp0(flag, "--gzip")) {
		compressor = "gzip";
	} else if (0 == g_strcmp0(flag, "--zstd")) {
		compressor = "zstd";
	} else if (0 == g_strcmp0(flag, "--xz")) {
		compressor = "xz";
	} else if (0 == g_strcmp0(flag, "--bzip2")) {
		compressor = "bzip2";
	}

	if (NULL != compressor && !wowam_fs_have_command(fs, compressor)) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_NOT_FOUND,
		            "%s is not available%s%s, which this archive needs",
		            compressor,
		            wowam_fs_is_remote(fs) ? " on " : "",
		            wowam_fs_is_remote(fs) ? wowam_fs_host(fs) : "");
		return FALSE;
	}

	argv = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(argv, g_strdup("tar"));
	g_ptr_array_add(argv, g_strdup("--extract"));
	g_ptr_array_add(argv, g_strdup("--file"));
	g_ptr_array_add(argv, g_strdup("-"));

	if ('\0' != flag[0]) {
		g_ptr_array_add(argv, g_strdup(flag));
	}

	g_ptr_array_add(argv, g_strdup("--directory"));
	g_ptr_array_add(argv, g_strdup(addons_dir));
	g_ptr_array_add(argv, g_strdup("--strip-components=2"));
	g_ptr_array_add(argv, g_strdup(WOWAM_BACKUP_ADDONS));
	g_ptr_array_add(argv, NULL);

	/* Reading from stdin lets the same call serve a local and a remote
	 * destination; the compression flag is explicit because tar cannot sniff
	 * a pipe. */
	return wowam_fs_run_from_file(fs, (const gchar * const *)argv->pdata,
	                              archive, error);
}
