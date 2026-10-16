/*
 * Copyright (C) 2026 Zach Podbielniak
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */

/* wowam-fs.c - filesystem access, local or over ssh */

/* Every operation that touches the World of Warcraft installation goes
 * through this file.  With no host they run in process or as a local child;
 * with one they run over a single multiplexed ssh connection.  The API half
 * of wowam is unaffected: downloads always happen locally, where the API key
 * is, and only the resulting archive is pushed across.
 */

#include "wowam.h"

#include <gio/gio.h>
#include <glib/gstdio.h>

#include <errno.h>
#include <string.h>

/* Extensions that contribute to an addon folder fingerprint and therefore
 * have to be staged locally before hashing. */
#define STAGED_PATTERNS "-iname \"*.toc\" -o -iname \"*.lua\" -o -iname \"*.xml\""

struct _WowamFs {
	gchar      *host;              /* NULL when local */
	gchar      *work_dir;          /* this connection's private scratch */
	gchar      *remote_work_dir;   /* scratch on the host */
	gchar      *ssh_program;
	gchar      *control_path;
	gint        has_trash;         /* -1 unknown, 0 no, 1 yes */
};

/* Quotes one argument for a remote POSIX shell.  Single quoting with the
 * close-escape-reopen trick is the only form safe for every byte, and it has
 * to be: the canonical path on a Proton install is
 * "Program Files (x86)/World of Warcraft". */
static void
append_quoted(
    GString        *out,
    const gchar    *argument
){
	const gchar *cursor;

	g_string_append_c(out, '\'');
	for (cursor = argument; '\0' != *cursor; cursor++) {
		if ('\'' == *cursor) {
			g_string_append(out, "'\\''");
		} else {
			g_string_append_c(out, *cursor);
		}
	}
	g_string_append_c(out, '\'');
}

static gchar *
quote_argv(
    const gchar * const    *argv
){
	g_autoptr(GString) out = NULL;
	gsize i;

	out = g_string_new(NULL);
	for (i = 0; NULL != argv[i]; i++) {
		if (i > 0) {
			g_string_append_c(out, ' ');
		}

		append_quoted(out, argv[i]);
	}

	return g_strdup(out->str);
}

/* Builds the ssh argument vector.  @allow_stdin is FALSE for everything but
 * the one call that pipes an archive across: without -n, ssh reads this
 * process's stdin, and in a loop that silently swallows whatever was feeding
 * it. */
static GPtrArray *
ssh_argv(
    WowamFs    *fs,
    gboolean    allow_stdin
){
	GPtrArray *argv;

	argv = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(argv, g_strdup(fs->ssh_program));
	g_ptr_array_add(argv, g_strdup("-o"));
	g_ptr_array_add(argv, g_strdup("BatchMode=yes"));
	g_ptr_array_add(argv, g_strdup("-o"));
	g_ptr_array_add(argv, g_strdup("ConnectTimeout=15"));
	g_ptr_array_add(argv, g_strdup("-o"));
	g_ptr_array_add(argv, g_strdup("ServerAliveInterval=30"));

	if (!allow_stdin) {
		g_ptr_array_add(argv, g_strdup("-n"));
	}

	if (NULL != fs->control_path) {
		g_ptr_array_add(argv, g_strdup("-o"));
		g_ptr_array_add(argv, g_strdup_printf("ControlPath=%s", fs->control_path));
	}

	return argv;
}

/* Spawns a child and collects its output.  Used for both local commands and
 * ssh invocations. */
static gboolean
spawn_capture(
    const gchar * const    *argv,
    const gchar            *stdin_path,
    gchar                 **out_stdout,
    gint                   *out_status,
    GError                **error
){
	g_autoptr(GSubprocessLauncher) launcher = NULL;
	g_autoptr(GSubprocess) process = NULL;
	g_autofree gchar *captured = NULL;
	GSubprocessFlags flags;

	flags = G_SUBPROCESS_FLAGS_STDOUT_PIPE;
	if (!wowam_log_is_verbose()) {
		flags |= G_SUBPROCESS_FLAGS_STDERR_SILENCE;
	}

	launcher = g_subprocess_launcher_new(flags);

	if (NULL != stdin_path) {
		g_subprocess_launcher_set_stdin_file_path(launcher, stdin_path);
	} else {
		/* Nothing to feed the child, and leaving our stdin attached lets a
		 * child consume input meant for us. */
		g_subprocess_launcher_set_stdin_file_path(launcher, "/dev/null");
	}

	process = g_subprocess_launcher_spawnv(launcher, argv, error);
	if (NULL == process) {
		return FALSE;
	}

	if (!g_subprocess_communicate_utf8(process, NULL, NULL, &captured, NULL, error)) {
		return FALSE;
	}

	if (NULL != out_status) {
		*out_status = g_subprocess_get_if_exited(process)
			? g_subprocess_get_exit_status(process)
			: -1;
	}

	if (NULL != out_stdout) {
		*out_stdout = g_steal_pointer(&captured);
	}

	return TRUE;
}

gboolean
wowam_fs_run(
    WowamFs             *fs,
    const gchar * const *argv,
    const gchar         *stdin_path,
    gchar              **out_stdout,
    gint                *out_status,
    GError             **error
){
	g_autoptr(GPtrArray) full = NULL;
	g_autofree gchar *command = NULL;

	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(argv != NULL, FALSE);

	if (NULL == fs->host) {
		return spawn_capture(argv, stdin_path, out_stdout, out_status, error);
	}

	full = ssh_argv(fs, NULL != stdin_path);
	g_ptr_array_add(full, g_strdup("--"));
	g_ptr_array_add(full, g_strdup(fs->host));

	command = quote_argv(argv);
	g_ptr_array_add(full, g_steal_pointer(&command));
	g_ptr_array_add(full, NULL);

	return spawn_capture((const gchar * const *)full->pdata, stdin_path,
	                     out_stdout, out_status, error);
}

/* Runs a short /bin/sh script, with arguments available as $1, $2 and so on.
 * This is how the operations that need globbing or a pipeline are expressed
 * identically on both sides. */
static gboolean
run_script(
    WowamFs             *fs,
    const gchar         *script,
    const gchar * const *arguments,
    const gchar         *stdin_path,
    gchar              **out_stdout,
    gint                *out_status,
    GError             **error
){
	g_autoptr(GPtrArray) argv = NULL;
	gsize i;

	argv = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(argv, g_strdup("sh"));
	g_ptr_array_add(argv, g_strdup("-c"));
	g_ptr_array_add(argv, g_strdup(script));
	g_ptr_array_add(argv, g_strdup(WOWAM_PROGRAM_NAME));

	for (i = 0; NULL != arguments && NULL != arguments[i]; i++) {
		g_ptr_array_add(argv, g_strdup(arguments[i]));
	}

	g_ptr_array_add(argv, NULL);

	return wowam_fs_run(fs, (const gchar * const *)argv->pdata, stdin_path,
	                    out_stdout, out_status, error);
}

WowamFs *
wowam_fs_new(
    const gchar    *host,
    const gchar    *work_dir,
    GError        **error
){
	g_autoptr(WowamFs) fs = NULL;
	g_autoptr(GPtrArray) argv = NULL;
	g_autofree gchar *remote = NULL;
	const gchar *mktemp_argv[] = { "mktemp", "-d", "-t", WOWAM_PROGRAM_NAME ".XXXXXXXX", NULL };
	const gchar *configured;
	gint status;

	g_return_val_if_fail(work_dir != NULL, NULL);

	fs = g_new0(WowamFs, 1);

	/* A private subdirectory per connection, so that sync - which opens two
	 * at once - cannot have them share a control socket or a staging path. */
	{
		g_autofree gchar *scope = NULL;
		gchar *cursor;

		scope = g_strdup((NULL != host && '\0' != host[0]) ? host : "local");
		for (cursor = scope; '\0' != *cursor; cursor++) {
			if (!g_ascii_isalnum(*cursor) && NULL == strchr("._@-", *cursor)) {
				*cursor = '_';
			}
		}

		fs->work_dir = g_build_filename(work_dir, scope, NULL);
	}

	if (0 != g_mkdir_with_parents(fs->work_dir, 0700)) {
		g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
		            "could not create %s", fs->work_dir);
		return NULL;
	}

	fs->has_trash = -1;

	configured = g_getenv("WOWAM_SSH");
	fs->ssh_program = g_strdup((NULL != configured && '\0' != configured[0])
		? configured
		: "ssh");

	if (NULL == host || '\0' == host[0]) {
		return g_steal_pointer(&fs);
	}

	fs->host = g_strdup(host);
	fs->control_path = g_build_filename(fs->work_dir, "ssh.sock", NULL);

	/* One shared connection: adopt and install each make a handful of calls,
	 * and a full handshake per call is the difference between a second and a
	 * minute. */
	wowam_debug("opening ssh connection to %s", fs->host);

	argv = ssh_argv(fs, FALSE);
	g_ptr_array_add(argv, g_strdup("-o"));
	g_ptr_array_add(argv, g_strdup("ControlMaster=yes"));
	g_ptr_array_add(argv, g_strdup("-o"));
	g_ptr_array_add(argv, g_strdup("ControlPersist=120"));
	g_ptr_array_add(argv, g_strdup("-f"));
	g_ptr_array_add(argv, g_strdup("-N"));
	g_ptr_array_add(argv, g_strdup("--"));
	g_ptr_array_add(argv, g_strdup(fs->host));
	g_ptr_array_add(argv, NULL);

	status = -1;
	if (!spawn_capture((const gchar * const *)argv->pdata, NULL, NULL, &status, error)) {
		return NULL;
	}

	if (0 != status) {
		g_clear_pointer(&fs->control_path, g_free);
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_HOST_UNREACHABLE,
		            "cannot reach '%s' over ssh", host);
		return NULL;
	}

	if (!wowam_fs_run(fs, mktemp_argv, NULL, &remote, &status, error)) {
		return NULL;
	}

	if (0 != status || NULL == remote) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_REMOTE_COMMAND,
		            "could not create a work directory on %s", host);
		return NULL;
	}

	fs->remote_work_dir = g_strdup(g_strstrip(remote));
	wowam_debug("remote work directory %s", fs->remote_work_dir);

	return g_steal_pointer(&fs);
}

void
wowam_fs_free(
    WowamFs    *fs
){
	if (NULL == fs) {
		return;
	}

	if (NULL != fs->host && NULL != fs->remote_work_dir) {
		const gchar *argv[] = { "rm", "-rf", "--", NULL, NULL };

		argv[3] = fs->remote_work_dir;
		(void)wowam_fs_run(fs, argv, NULL, NULL, NULL, NULL);
	}

	if (NULL != fs->host && NULL != fs->control_path) {
		g_autoptr(GPtrArray) argv = ssh_argv(fs, FALSE);

		g_ptr_array_add(argv, g_strdup("-O"));
		g_ptr_array_add(argv, g_strdup("exit"));
		g_ptr_array_add(argv, g_strdup("--"));
		g_ptr_array_add(argv, g_strdup(fs->host));
		g_ptr_array_add(argv, NULL);
		(void)spawn_capture((const gchar * const *)argv->pdata, NULL, NULL, NULL, NULL);
	}

	g_free(fs->host);
	g_free(fs->work_dir);
	g_free(fs->remote_work_dir);
	g_free(fs->ssh_program);
	g_free(fs->control_path);
	g_free(fs);
}

gboolean
wowam_fs_is_remote(
    WowamFs    *fs
){
	g_return_val_if_fail(fs != NULL, FALSE);

	return NULL != fs->host;
}

const gchar *
wowam_fs_host(
    WowamFs    *fs
){
	g_return_val_if_fail(fs != NULL, NULL);

	return fs->host;
}

/* A local test needs no child process; a remote one is a single test(1). */
static gboolean
check_path(
    WowamFs        *fs,
    const gchar    *path,
    GFileTest       test,
    const gchar    *flag
){
	const gchar *argv[] = { "test", NULL, NULL, NULL };
	gint status;

	if (NULL == fs->host) {
		return g_file_test(path, test);
	}

	argv[1] = flag;
	argv[2] = path;

	status = -1;
	if (!wowam_fs_run(fs, argv, NULL, NULL, &status, NULL)) {
		return FALSE;
	}

	return 0 == status;
}

gboolean
wowam_fs_is_dir(
    WowamFs        *fs,
    const gchar    *path
){
	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(path != NULL, FALSE);

	return check_path(fs, path, G_FILE_TEST_IS_DIR, "-d");
}

gboolean
wowam_fs_is_file(
    WowamFs        *fs,
    const gchar    *path
){
	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(path != NULL, FALSE);

	return check_path(fs, path, G_FILE_TEST_IS_REGULAR, "-f");
}

gboolean
wowam_fs_exists(
    WowamFs        *fs,
    const gchar    *path
){
	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(path != NULL, FALSE);

	return check_path(fs, path, G_FILE_TEST_EXISTS, "-e");
}

gboolean
wowam_fs_make_directory(
    WowamFs        *fs,
    const gchar    *path,
    GError        **error
){
	const gchar *argv[] = { "mkdir", "-p", "--", NULL, NULL };
	gint status;

	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(path != NULL, FALSE);

	if (NULL == fs->host) {
		if (0 != g_mkdir_with_parents(path, 0755)) {
			g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
			            "could not create %s", path);
			return FALSE;
		}

		return TRUE;
	}

	argv[3] = path;
	status = -1;
	if (!wowam_fs_run(fs, argv, NULL, NULL, &status, error)) {
		return FALSE;
	}

	if (0 != status) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_REMOTE_COMMAND,
		            "could not create %s on %s", path, fs->host);
		return FALSE;
	}

	return TRUE;
}

gchar *
wowam_fs_read_file(
    WowamFs        *fs,
    const gchar    *path,
    GError        **error
){
	const gchar *argv[] = { "cat", "--", NULL, NULL };
	g_autofree gchar *contents = NULL;
	gint status;

	g_return_val_if_fail(fs != NULL, NULL);
	g_return_val_if_fail(path != NULL, NULL);

	if (NULL == fs->host) {
		if (!g_file_get_contents(path, &contents, NULL, error)) {
			return NULL;
		}

		return g_steal_pointer(&contents);
	}

	argv[2] = path;
	status = -1;
	if (!wowam_fs_run(fs, argv, NULL, &contents, &status, error)) {
		return NULL;
	}

	if (0 != status) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_REMOTE_COMMAND,
		            "could not read %s on %s", path, fs->host);
		return NULL;
	}

	return g_steal_pointer(&contents);
}

/* Splits captured output into non-empty lines. */
static GPtrArray *
split_lines(
    const gchar    *text
){
	GPtrArray *lines;
	g_auto(GStrv) parts = NULL;
	gsize i;

	lines = g_ptr_array_new_with_free_func(g_free);
	if (NULL == text) {
		return lines;
	}

	parts = g_strsplit(text, "\n", -1);
	for (i = 0; NULL != parts[i]; i++) {
		g_strstrip(parts[i]);

		if ('\0' != parts[i][0]) {
			g_ptr_array_add(lines, g_strdup(parts[i]));
		}
	}

	return lines;
}

GPtrArray *
wowam_fs_list_directories(
    WowamFs        *fs,
    const gchar    *path,
    const gchar    *pattern,
    GError        **error
){
	/* The glob has to be expanded where the files are, so even the local
	 * case goes through sh rather than duplicating the matching here. */
	static const gchar *script =
		"cd \"$1\" 2>/dev/null || exit 0\n"
		"for entry in $2\n"
		"do\n"
		"\tif [ -d \"$entry\" ]\n"
		"\tthen\n"
		"\t\tprintf '%s\\n' \"${entry%/}\"\n"
		"\tfi\n"
		"done\n";
	g_autofree gchar *glob = NULL;
	g_autofree gchar *output = NULL;
	const gchar *arguments[3];
	GPtrArray *names;

	g_return_val_if_fail(fs != NULL, NULL);
	g_return_val_if_fail(path != NULL, NULL);

	glob = g_strdup_printf("%s/", (NULL != pattern) ? pattern : "*");
	arguments[0] = path;
	arguments[1] = glob;
	arguments[2] = NULL;

	if (!run_script(fs, script, arguments, NULL, &output, NULL, error)) {
		return NULL;
	}

	names = split_lines(output);
	g_ptr_array_sort_values(names, (GCompareFunc)g_strcmp0);
	return names;
}

gboolean
wowam_fs_has_trash(
    WowamFs    *fs
){
	static const gchar *script = "command -v trash >/dev/null 2>&1\n";
	gint status;

	g_return_val_if_fail(fs != NULL, FALSE);

	if (fs->has_trash >= 0) {
		return 1 == fs->has_trash;
	}

	status = -1;
	if (!run_script(fs, script, NULL, NULL, NULL, &status, NULL)) {
		fs->has_trash = 0;
		return FALSE;
	}

	fs->has_trash = (0 == status) ? 1 : 0;
	return 1 == fs->has_trash;
}

gboolean
wowam_fs_remove_tree(
    WowamFs        *fs,
    const gchar    *path,
    GError        **error
){
	const gchar *trash_argv[] = { "trash", "--", NULL, NULL };
	const gchar *rm_argv[] = { "rm", "-rf", "--", NULL, NULL };
	const gchar * const *argv;
	gint status;

	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(path != NULL, FALSE);

	if (wowam_fs_has_trash(fs)) {
		wowam_debug("trash %s", path);
		trash_argv[2] = path;
		argv = trash_argv;
	} else {
		wowam_debug("rm -rf %s", path);
		rm_argv[3] = path;
		argv = rm_argv;
	}

	status = -1;
	if (!wowam_fs_run(fs, argv, NULL, NULL, &status, error)) {
		return FALSE;
	}

	if (0 != status) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_REMOTE_COMMAND,
		            "could not delete %s", path);
		return FALSE;
	}

	return TRUE;
}

gboolean
wowam_fs_extract_archive(
    WowamFs        *fs,
    const gchar    *archive,
    const gchar    *destination,
    GError        **error
){
	static const gchar *copy_script = "cat > \"$1\"\n";
	g_autoptr(WowamZip) zip = NULL;
	g_autofree gchar *base = NULL;
	g_autofree gchar *remote_archive = NULL;
	const gchar *arguments[2];
	const gchar *unzip_argv[] = { "unzip", "-q", "-o", "--", NULL, "-d", NULL, NULL };
	const gchar *rm_argv[] = { "rm", "-f", "--", NULL, NULL };
	gint status;

	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(archive != NULL, FALSE);
	g_return_val_if_fail(destination != NULL, FALSE);

	/* Locally the archive is read in process, which keeps the path checks and
	 * the CRC verification in one place. */
	if (NULL == fs->host) {
		zip = wowam_zip_open(archive, error);
		if (NULL == zip) {
			return FALSE;
		}

		return wowam_zip_extract(zip, destination, error);
	}

	/* Remotely, unzip does the work, because streaming the members over ssh
	 * one at a time would be far slower than one copy plus one unzip.  The
	 * archive has already been validated locally by the caller. */
	base = g_path_get_basename(archive);
	remote_archive = g_build_filename(fs->remote_work_dir, base, NULL);

	wowam_debug("copying %s to %s", base, fs->host);

	arguments[0] = remote_archive;
	arguments[1] = NULL;
	status = -1;
	if (!run_script(fs, copy_script, arguments, archive, NULL, &status, error)) {
		return FALSE;
	}

	if (0 != status) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_REMOTE_COMMAND,
		            "could not copy the archive to %s", fs->host);
		return FALSE;
	}

	unzip_argv[4] = remote_archive;
	unzip_argv[6] = destination;
	status = -1;
	if (!wowam_fs_run(fs, unzip_argv, NULL, NULL, &status, error)) {
		return FALSE;
	}

	rm_argv[3] = remote_archive;
	(void)wowam_fs_run(fs, rm_argv, NULL, NULL, NULL, NULL);

	if (0 != status) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_REMOTE_COMMAND,
		            "unzip failed on %s", fs->host);
		return FALSE;
	}

	return TRUE;
}

gchar *
wowam_fs_stage_addon_files(
    WowamFs        *fs,
    const gchar    *addons_dir,
    GError        **error
){
	static const gchar *script =
		"cd \"$1\" 2>/dev/null || exit 0\n"
		"find . -type f \\( " STAGED_PATTERNS " \\) -print0 |\n"
		"\ttar -czf - --null --no-recursion -T -\n";
	g_autofree gchar *staging = NULL;
	g_autofree gchar *archive = NULL;
	const gchar *tar_argv[] = { "tar", "-xzf", NULL, "-C", NULL, NULL };
	gint status;

	g_return_val_if_fail(fs != NULL, NULL);
	g_return_val_if_fail(addons_dir != NULL, NULL);

	if (NULL == fs->host) {
		return g_strdup(addons_dir);
	}

	staging = g_build_filename(fs->work_dir, "addon-files", NULL);
	if (0 != g_mkdir_with_parents(staging, 0755)) {
		g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno),
		            "could not create %s", staging);
		return NULL;
	}

	wowam_debug("fetching .toc, .lua and .xml files from %s", fs->host);

	/* One stream rather than one connection per file: a real installation
	 * has thousands of them. */
	archive = g_build_filename(fs->work_dir, "addon-files.tar.gz", NULL);

	{
		g_autoptr(GPtrArray) argv = NULL;
		g_autoptr(GSubprocessLauncher) launcher = NULL;
		g_autoptr(GSubprocess) process = NULL;
		g_autofree gchar *command = NULL;
		const gchar *sh_argv[] = { "sh", "-c", NULL, WOWAM_PROGRAM_NAME, NULL, NULL };

		sh_argv[2] = script;
		sh_argv[4] = addons_dir;

		argv = ssh_argv(fs, FALSE);
		g_ptr_array_add(argv, g_strdup("--"));
		g_ptr_array_add(argv, g_strdup(fs->host));
		command = quote_argv(sh_argv);
		g_ptr_array_add(argv, g_steal_pointer(&command));
		g_ptr_array_add(argv, NULL);

		/* No STDOUT_PIPE here: redirecting stdout to a file and asking for a
		 * pipe are mutually exclusive, and the tar stream goes to the file. */
		launcher = g_subprocess_launcher_new(
			wowam_log_is_verbose()
				? G_SUBPROCESS_FLAGS_NONE
				: G_SUBPROCESS_FLAGS_STDERR_SILENCE);
		g_subprocess_launcher_set_stdin_file_path(launcher, "/dev/null");
		g_subprocess_launcher_set_stdout_file_path(launcher, archive);

		process = g_subprocess_launcher_spawnv(launcher,
			(const gchar * const *)argv->pdata, error);
		if (NULL == process) {
			return NULL;
		}

		if (!g_subprocess_wait_check(process, NULL, error)) {
			return NULL;
		}
	}

	tar_argv[2] = archive;
	tar_argv[4] = staging;
	status = -1;
	if (!spawn_capture(tar_argv, NULL, NULL, &status, error)) {
		return NULL;
	}

	if (0 != status) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_REMOTE_COMMAND,
		            "could not unpack addon metadata from %s", fs->host);
		return NULL;
	}

	return g_steal_pointer(&staging);
}

GPtrArray *
wowam_fs_discover_installations(
    WowamFs    *fs,
    GError    **error
){
	/* The Flatpak Steam Proton prefix comes first because that is where a
	 * Battle.net installed through Steam ends up, and it is a path nobody
	 * wants to type.  A candidate counts when it holds a _flavor_ directory. */
	static const gchar *script =
		"set -- \\\n"
		"\t\"$HOME\"/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/compatdata/*/pfx/drive_c/\"Program Files (x86)/World of Warcraft\" \\\n"
		"\t\"$HOME\"/.var/app/com.valvesoftware.Steam/.local/share/Steam/steamapps/common/\"World of Warcraft\" \\\n"
		"\t\"$HOME\"/.local/share/Steam/steamapps/compatdata/*/pfx/drive_c/\"Program Files (x86)/World of Warcraft\" \\\n"
		"\t\"$HOME\"/.local/share/Steam/steamapps/common/\"World of Warcraft\" \\\n"
		"\t\"$HOME\"/.steam/steam/steamapps/compatdata/*/pfx/drive_c/\"Program Files (x86)/World of Warcraft\" \\\n"
		"\t\"$HOME\"/Games/battlenet/drive_c/\"Program Files (x86)/World of Warcraft\" \\\n"
		"\t\"$HOME\"/Games/\"World of Warcraft\" \\\n"
		"\t\"$HOME\"/.wine/drive_c/\"Program Files (x86)/World of Warcraft\" \\\n"
		"\t/opt/\"World of Warcraft\"\n"
		"for candidate\n"
		"do\n"
		"\t[ -d \"$candidate\" ] || continue\n"
		"\tfor flavor in \"$candidate\"/_*_/\n"
		"\tdo\n"
		"\t\tif [ -d \"$flavor\" ]\n"
		"\t\tthen\n"
		"\t\t\tprintf '%s\\n' \"$candidate\"\n"
		"\t\t\tbreak\n"
		"\t\tfi\n"
		"\tdone\n"
		"done\n";
	g_autofree gchar *output = NULL;

	g_return_val_if_fail(fs != NULL, NULL);

	if (!run_script(fs, script, NULL, NULL, &output, NULL, error)) {
		return NULL;
	}

	return split_lines(output);
}

gchar *
wowam_fs_remote_path(
    WowamFs        *fs,
    const gchar    *relative
){
	g_return_val_if_fail(fs != NULL, NULL);
	g_return_val_if_fail(relative != NULL, NULL);

	if (NULL == fs->host || NULL == fs->remote_work_dir) {
		return NULL;
	}

	return g_build_filename(fs->remote_work_dir, relative, NULL);
}

gboolean
wowam_fs_have_command(
    WowamFs        *fs,
    const gchar    *command
){
	static const gchar *script = "command -v \"$1\" >/dev/null 2>&1\n";
	const gchar *arguments[2];
	gint status;

	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(command != NULL, FALSE);

	arguments[0] = command;
	arguments[1] = NULL;

	status = -1;
	if (!run_script(fs, script, arguments, NULL, NULL, &status, NULL)) {
		return FALSE;
	}

	return 0 == status;
}

gboolean
wowam_fs_write_file(
    WowamFs        *fs,
    const gchar    *local_source,
    const gchar    *path,
    GError        **error
){
	/* shellcheck-style note: expanded by the remote shell, not this one. */
	static const gchar *script = "cat > \"$1\"\n";
	const gchar *arguments[2];
	gint status;

	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(local_source != NULL, FALSE);
	g_return_val_if_fail(path != NULL, FALSE);

	if (NULL == fs->host) {
		g_autoptr(GFile) source = g_file_new_for_path(local_source);
		g_autoptr(GFile) target = g_file_new_for_path(path);

		return g_file_copy(source, target, G_FILE_COPY_OVERWRITE,
		                   NULL, NULL, NULL, error);
	}

	arguments[0] = path;
	arguments[1] = NULL;

	status = -1;
	if (!run_script(fs, script, arguments, local_source, NULL, &status, error)) {
		return FALSE;
	}

	if (0 != status) {
		g_set_error(error, WOWAM_ERROR, WOWAM_ERROR_REMOTE_COMMAND,
		            "could not write %s on %s", path, fs->host);
		return FALSE;
	}

	return TRUE;
}

/* Spawns a child with stdout redirected to a file.  Shared by the two
 * streaming helpers below, which differ only in direction. */
static gboolean
spawn_redirected(
    const gchar * const    *argv,
    const gchar            *stdin_path,
    const gchar            *stdout_path,
    GError                **error
){
	g_autoptr(GSubprocessLauncher) launcher = NULL;
	g_autoptr(GSubprocess) process = NULL;

	launcher = g_subprocess_launcher_new(
		wowam_log_is_verbose()
			? G_SUBPROCESS_FLAGS_NONE
			: G_SUBPROCESS_FLAGS_STDERR_SILENCE);

	g_subprocess_launcher_set_stdin_file_path(launcher,
		(NULL != stdin_path) ? stdin_path : "/dev/null");

	if (NULL != stdout_path) {
		g_subprocess_launcher_set_stdout_file_path(launcher, stdout_path);
	}

	process = g_subprocess_launcher_spawnv(launcher, argv, error);
	if (NULL == process) {
		return FALSE;
	}

	return g_subprocess_wait_check(process, NULL, error);
}

/* Builds the full argument vector for one command, wrapping it in ssh when
 * the installation is remote. */
static GPtrArray *
build_command(
    WowamFs             *fs,
    const gchar * const *argv,
    gboolean             allow_stdin
){
	GPtrArray *full;
	gsize i;

	if (NULL == fs->host) {
		full = g_ptr_array_new_with_free_func(g_free);

		for (i = 0; NULL != argv[i]; i++) {
			g_ptr_array_add(full, g_strdup(argv[i]));
		}

		g_ptr_array_add(full, NULL);
		return full;
	}

	full = ssh_argv(fs, allow_stdin);
	g_ptr_array_add(full, g_strdup("--"));
	g_ptr_array_add(full, g_strdup(fs->host));
	g_ptr_array_add(full, quote_argv(argv));
	g_ptr_array_add(full, NULL);
	return full;
}

gboolean
wowam_fs_run_to_file(
    WowamFs             *fs,
    const gchar * const *argv,
    const gchar         *local_destination,
    GError             **error
){
	g_autoptr(GPtrArray) full = NULL;

	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(argv != NULL, FALSE);
	g_return_val_if_fail(local_destination != NULL, FALSE);

	full = build_command(fs, argv, FALSE);
	return spawn_redirected((const gchar * const *)full->pdata, NULL,
	                        local_destination, error);
}

gboolean
wowam_fs_run_from_file(
    WowamFs             *fs,
    const gchar * const *argv,
    const gchar         *local_source,
    GError             **error
){
	g_autoptr(GPtrArray) full = NULL;

	g_return_val_if_fail(fs != NULL, FALSE);
	g_return_val_if_fail(argv != NULL, FALSE);
	g_return_val_if_fail(local_source != NULL, FALSE);

	full = build_command(fs, argv, TRUE);
	return spawn_redirected((const gchar * const *)full->pdata, local_source,
	                        NULL, error);
}
